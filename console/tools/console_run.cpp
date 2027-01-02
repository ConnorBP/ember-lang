// console_run - run an ember cart headlessly through the console's C ABI (native only).
// Contract: docs/planning/plan_RETRO_CONSOLE.md 2.19 and 2.20; docs/planning/plan_CART2_LIFESIM.md 2.5 and 2.6.
//
//   console_run <cart.ember> [--ticks N] [--seed S] [--input std|hello|home|none|"t:mask[:lx:ly:rx:ry],..."]
//               [--dump "t,t,..." --out DIR [--dump-lit]] [--swap FILE@TICK] [--quiet]
//               [--watch "name,name[i],..."] [--watch-every N] [--saves-in PATH] [--saves-out PATH]
//               [--audio FILE [--audio-mix]] [--trace FILE] [--backend interp|auto|jit] [--jit-level N] [--timing] [--prof FILE] [--wasm-check] [--wasm-out FILE] [--test-private-stack]
//
// --backend: auto (the default: the native JIT, the whole cart falls back to the interpreter on any refusal and says why
// on stderr, as the native frontends do), interp (the ThinIR interpreter) or jit (auto, but exit 3 with the reason if it
// fell back: the gates use it). EMBER_CONSOLE_BACKEND supplies the default.
// --jit-level N: the code generation level of the JIT (docs/planning/plan_ARM_SPEED.md section 4): 0 plain, 1 tidy, 2 lean, or a list
// of option words (forward,operands,cmpbr,index,layout,framesp) to hunt a fault. Beats the variable EMBER_JIT_LEVEL; without both it is
// the build's default (CMake EMBER_JIT_LEVEL_DEFAULT). stderr's "backend:" line names the level. stdout is the same on every backend. --timing prints a TIMING line with the per-tick wall
// time of ec_tick (mean, p50, p99, max, ticks over 16.7 ms) and a TIMING2 line (p99.9, ticks over 4 ms).
// A COST line (and COST-WARN lines) follows: the p99 tick's units as milliseconds on the handheld and in the browser (rates in
// ember_console.hpp), a warning when either is over a frame.
// --trace FILE: one line a tick, "t units picture sound" (the unit count, FNV-1a of the framebuffer and of the tick's sound records), so two
// builds can be compared tick by tick and not only at the end (tools/perf/interp_same.sh).
// --interp-audit: every function the interpreter decodes is checked (interp_bc::audit); exit 99 with the function's name when it is wrong. And a
// line `INTERP functions=N canonical=M` after the load: M of them are not decoded (each on a line of its own, with the reason); they run several
// times slower. --interp-fault N: a deliberate fault in the decoder (interp_bc::BcFault), for controls.
// --prof FILE samples the program counter (SIGPROF, Linux) for tools/perf/prof_symbolize.py.
//
// --test-private-stack (Linux, macOS; tests only): every tick runs on a private 1 MiB stack, so each call of a JIT module takes
// the per-call interpreter fallback; the count is reported on stderr and, with --backend jit, makes the exit code 3.
//
// Exit code: 0 ok, 70 trap, 2 compile error or bad usage, 3 --backend jit but part of the run was on the interpreter.
// Darwin hides the machine-context member of ucontext_t unless _XOPEN_SOURCE is defined at the FIRST system header, so these
// come before every include (a late define leaves the struct short and getcontext overruns it).
#if defined(__APPLE__)
#ifndef _XOPEN_SOURCE
#define _XOPEN_SOURCE 600
#endif
#ifndef _DARWIN_C_SOURCE
#define _DARWIN_C_SOURCE 1
#endif
#endif

#include "ember_console.hpp"
#include "thin_interp.hpp"
#include "input_script.hpp"
#include "lit.hpp"
#include "prof_sampler.hpp"

#if defined(__linux__) || defined(__APPLE__)
#define CONSOLE_RUN_HAS_UCONTEXT 1
#include <ucontext.h>
#endif

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace {

#if defined(CONSOLE_RUN_HAS_UCONTEXT)
// --test-private-stack: every ec_tick runs on a 1 MiB malloc'ed stack, so safety::stack_headroom_bytes() is unknown
// (SIZE_MAX) and every call of a JIT module takes the per-call interpreter fallback. The deterministic trigger the
// tests use for the fallback counter and the "headroom unknown" branch (not for production use).
ucontext_t g_main_uc, g_fiber_uc;
int g_fiber_mask = 0, g_fiber_rc = 0;
int g_fiber_axes[4] = {0, 0, 0, 0};
void* g_fiber_stack = nullptr;
constexpr size_t kFiberStackBytes = size_t(1) << 20;
void fiber_tick() { g_fiber_rc = ec_tick_ex(g_fiber_mask, g_fiber_axes[0], g_fiber_axes[1], g_fiber_axes[2], g_fiber_axes[3]); }
int tick_on_private_stack(int mask, const int* axes) {
    if (!g_fiber_stack) g_fiber_stack = std::malloc(kFiberStackBytes);
    if (!g_fiber_stack || getcontext(&g_fiber_uc) != 0) return ec_tick_ex(mask, axes[0], axes[1], axes[2], axes[3]);
    g_fiber_uc.uc_stack.ss_sp = g_fiber_stack;
    g_fiber_uc.uc_stack.ss_size = kFiberStackBytes;
    g_fiber_uc.uc_link = &g_main_uc;
    makecontext(&g_fiber_uc, fiber_tick, 0);
    g_fiber_mask = mask;
    for (int i = 0; i < 4; ++i) g_fiber_axes[i] = axes[i];
    swapcontext(&g_main_uc, &g_fiber_uc);
    return g_fiber_rc;
}
#endif

bool read_file(const std::string& path, std::string* out) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    char buf[8192];
    size_t n;
    out->clear();
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) out->append(buf, n);
    std::fclose(f);
    return true;
}

// Scripted inputs (2.20): t -> mask changes.
std::map<int, int> std_input() {
    std::map<int, int> m;
    m[30] = 64;
    m[31] = 0;
    for (int t = 100; t <= 1450; t += 50) { m[t] = 16; m[t + 12] = 0; }
    m[2400] = 16;
    m[2412] = 0;
    for (int t = 2450; t <= 3550; t += 50) { m[t] = 16; m[t + 12] = 0; }
    return m;
}
std::map<int, int> hello_input() {
    return {{10, 2}, {40, 0}, {50, 16}, {51, 0}, {60, 32}, {61, 0}};
}
// The HOMEFIRE script (plan_CART2_LIFESIM 2.6). Every press is a 1-tick tap followed by a release tick.
std::map<int, int> home_input() {
    std::map<int, int> m;
    const int taps[][2] = {{30, 64},  {90, 16},  {100, 16}, {400, 16}, {430, 16}, {460, 16}, {490, 16},
                           {520, 16}, {550, 16}, {580, 16}, {640, 32}, {700, 128}, {720, 32}, {740, 16},
                           {760, 16}, {780, 8},  {800, 8},  {820, 16}, {840, 128}};
    for (const auto& t : taps) { m[t[0]] = t[1]; m[t[0] + 1] = 0; }
    return m;
}
bool parse_input(const std::string& s, std::map<int, ember::console::ScriptFrame>* out) {
    out->clear();
    std::map<int, int> preset;
    bool is_preset = true;
    if (s == "none") return true;
    else if (s == "std") preset = std_input();
    else if (s == "hello") preset = hello_input();
    else if (s == "home") preset = home_input();
    else is_preset = false;
    if (is_preset) {
        for (const auto& kv : preset) { ember::console::ScriptFrame f; f.mask = kv.second; (*out)[kv.first] = f; }
        return true;
    }
    return ember::console::parse_input_list(s, out);
}
bool parse_int_list(const std::string& s, std::vector<int>* out) {
    size_t i = 0;
    while (i < s.size()) {
        size_t e = s.find(',', i);
        if (e == std::string::npos) e = s.size();
        char* end = nullptr;
        const std::string item = s.substr(i, e - i);
        const long v = std::strtol(item.c_str(), &end, 10);
        if (item.empty() || !end || *end) return false;
        out->push_back(int(v));
        i = e + 1;
    }
    return true;
}

uint32_t fnv(const uint8_t* p, size_t n) {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; ++i) { h ^= p[i]; h *= 16777619u; }
    return h;
}

bool write_ppm(const std::string& path) {
    const uint8_t* fb = ec_framebuffer();
    const uint8_t* pal = ec_palette_rgba();
    const int w = ec_width(), h = ec_height(), k = 3;
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    std::fprintf(f, "P6\n%d %d\n255\n", w * k, h * k);
    std::vector<uint8_t> row(size_t(w) * k * 3);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x)
            for (int dx = 0; dx < k; ++dx) {
                const uint8_t* c = pal + 4 * (fb[y * w + x] & 15);
                uint8_t* o = &row[size_t(x * k + dx) * 3];
                o[0] = c[0]; o[1] = c[1]; o[2] = c[2];
            }
        for (int dy = 0; dy < k; ++dy) std::fwrite(row.data(), 1, row.size(), f);
    }
    std::fclose(f);
    return true;
}

// --dump-lit: the FX-off picture, palette bytes through the screen backlight and the light plane when it is on
// (lit.hpp), 3x like write_ppm.
bool write_lit_ppm(const std::string& path, int level, const uint8_t* plane) {
    const uint8_t* fb = ec_framebuffer();
    const uint8_t* pal = ec_palette_rgba();
    const int w = ec_width(), h = ec_height(), k = 3;
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    std::fprintf(f, "P6\n%d %d\n255\n", w * k, h * k);
    std::vector<uint8_t> img(size_t(w) * k * size_t(h) * k * 3);
    ember::console::lit::frame(fb, pal, plane, level, w, h, k, img.data());
    std::fwrite(img.data(), 1, img.size(), f);
    std::fclose(f);
    return true;
}

void print_log(int tick, bool quiet) {
    const int n = ec_log_len();
    if (n > 0 && !quiet) {
        const std::string text(ec_log_ptr(), size_t(n));
        size_t i = 0;
        while (i < text.size()) {
            size_t e = text.find('\n', i);
            if (e == std::string::npos) e = text.size();
            std::printf("LOG t%d %s\n", tick, text.substr(i, e - i).c_str());
            i = e + 1;
        }
    }
    ec_log_clear();
}

std::string last_trap_record() {
    const std::string d(ec_diag_ptr(), size_t(ec_diag_len()));
    std::string last;
    size_t i = 0;
    while (i < d.size()) {
        size_t e = d.find('\n', i);
        if (e == std::string::npos) e = d.size();
        if (d.compare(i, 5, "trap\t") == 0) last = d.substr(i, e - i);
        i = e + 1;
    }
    return last;
}

void usage() {
    std::fprintf(stderr,
                 "usage: console_run <cart.ember> [--ticks N] [--seed S] [--input std|hello|home|none|\"t:mask[:lx:ly:rx:ry],...\"]\n"
                 "                   [--dump \"t,t,...\" --out DIR [--dump-lit]] [--swap FILE@TICK] [--quiet]\n"
                 "                   [--watch \"name,name[i],...\"] [--watch-every N]\n"
                 "                   [--saves-in PATH] [--saves-out PATH] [--audio FILE [--audio-mix]] [--trace FILE]\n"
                 "                   [--backend interp|auto|jit] [--jit-level 0|1|2|WORDS] [--timing] [--prof FILE] [--jit-map FILE] [--interp-audit] [--interp-fault N]\n");
}

// --watch (plan_CART2_LIFESIM 2.5): `name` is a scalar global, `name[i]` element i of an i64 array global; a list or a map global
// prints its length and its first entries (`nums=5[0,11,22,33,44]`, `ages=1{"Romi":7}`), `nums[2]` and `ages[Romi]` an entry.
void print_watch(int tick, const std::vector<std::string>& names) {
    std::printf("watch t%d", tick);
    for (const std::string& n : names) {
        int64_t v = 0;
        bool ok = false;
        std::string text;
        if (ember::console::debug::watch_value(n.c_str(), &text)) {   // a list or a map
            std::printf(" %s=%s", n.c_str(), text.c_str());
            continue;
        }
        const size_t lb = n.find('[');
        if (lb == std::string::npos) {
            ok = ember::console::debug::read_global_i64(n.c_str(), &v);
        } else if (n.size() > lb + 2 && n.back() == ']') {
            char* end = nullptr;
            const std::string idx = n.substr(lb + 1, n.size() - lb - 2);
            const long long i = std::strtoll(idx.c_str(), &end, 10);
            if (end && !*end && i >= 0 && i < (1LL << 40))
                ok = ember::console::debug::read_global_field_i64(n.substr(0, lb).c_str(), int64_t(8 * i), &v);
        }
        if (ok) std::printf(" %s=%lld", n.c_str(), (long long)v);
        else std::printf(" %s=?", n.c_str());
    }
    std::printf("\n");
}

bool split_names(const std::string& s, std::vector<std::string>* out) {
    size_t i = 0;
    while (i <= s.size()) {
        size_t e = s.find(',', i);
        if (e == std::string::npos) e = s.size();
        const std::string item = s.substr(i, e - i);
        if (item.empty()) return false;
        out->push_back(item);
        i = e + 1;
    }
    return true;
}

// --saves-in: up to 64 whitespace-separated decimal integers; missing values stay 0.
bool read_saves_in(const std::string& path) {
    std::string text;
    if (!read_file(path, &text)) return false;
    int32_t* s = ec_saves();
    for (int i = 0; i < ember::console::kSaveSlots; ++i) s[i] = 0;
    size_t i = 0;
    int n = 0;
    while (true) {
        while (i < text.size() && std::isspace(static_cast<unsigned char>(text[i]))) ++i;
        if (i >= text.size() || n >= ember::console::kSaveSlots) break;
        char* end = nullptr;
        const long long v = std::strtoll(text.c_str() + i, &end, 10);
        if (end == text.c_str() + i || (*end && !std::isspace(static_cast<unsigned char>(*end)))) return false;
        s[n++] = int32_t(std::max<long long>(INT32_MIN, std::min<long long>(INT32_MAX, v)));
        i = size_t(end - text.c_str());
    }
    return true;
}

void write_saves_out(const std::string& path) {
    if (path.empty()) return;
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) { std::fprintf(stderr, "console_run: cannot write %s\n", path.c_str()); return; }
    const int32_t* s = ec_saves();
    for (int i = 0; i < ember::console::kSaveSlots; ++i) std::fprintf(f, i ? " %d" : "%d", int(s[i]));
    std::fputc('\n', f);
    std::fclose(f);
}

bool load_source(const std::string& src, int flags, int* rc) {
    char* p = ec_src_buffer(int(src.size()));
    if (!p) return false;
    if (!src.empty()) std::memcpy(p, src.data(), src.size());
    *rc = ec_load(int(src.size()), flags);
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    std::string cart, input = "none", out_dir, swap_arg;
    long ticks = 3600;
    long long seed = 12648430;
    std::vector<int> dumps;
    bool quiet = false, dump_lit = false, interp_audit = false;
    std::string watch_arg, saves_in, saves_out;
    std::vector<std::string> watch_names;
    long watch_every = 0;
    std::string audio_out, trace_out, backend_arg, prof_out, jit_level_arg, jit_map_out;
    bool audio_mix = false;
    bool timing = false, private_stack = false, wasm_check = false;
    std::string wasm_out;
    if (const char* eb = std::getenv("EMBER_CONSOLE_BACKEND")) backend_arg = eb;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto need = [&](const char* what) -> const char* {
            if (i + 1 >= argc) { std::fprintf(stderr, "console_run: %s needs a value\n", what); return nullptr; }
            return argv[++i];
        };
        if (a == "--ticks") { const char* v = need("--ticks"); if (!v) return 2; ticks = std::strtol(v, nullptr, 10); }
        else if (a == "--seed") { const char* v = need("--seed"); if (!v) return 2; seed = std::strtoll(v, nullptr, 0); }
        else if (a == "--input") { const char* v = need("--input"); if (!v) return 2; input = v; }
        else if (a == "--dump") { const char* v = need("--dump"); if (!v) return 2; if (!parse_int_list(v, &dumps)) { usage(); return 2; } }
        else if (a == "--out") { const char* v = need("--out"); if (!v) return 2; out_dir = v; }
        else if (a == "--swap") { const char* v = need("--swap"); if (!v) return 2; swap_arg = v; }
        else if (a == "--watch") { const char* v = need("--watch"); if (!v) return 2; watch_arg = v; if (!split_names(watch_arg, &watch_names)) { usage(); return 2; } }
        else if (a == "--watch-every") { const char* v = need("--watch-every"); if (!v) return 2; watch_every = std::strtol(v, nullptr, 10); if (watch_every < 1) { usage(); return 2; } }
        else if (a == "--audio") { const char* v = need("--audio"); if (!v) return 2; audio_out = v; }
        else if (a == "--audio-mix") audio_mix = true;
        else if (a == "--trace") { const char* v = need("--trace"); if (!v) return 2; trace_out = v; }
        else if (a == "--saves-in") { const char* v = need("--saves-in"); if (!v) return 2; saves_in = v; }
        else if (a == "--saves-out") { const char* v = need("--saves-out"); if (!v) return 2; saves_out = v; }
        else if (a == "--backend") { const char* v = need("--backend"); if (!v) return 2; backend_arg = v; }
        else if (a == "--jit-level") { const char* v = need("--jit-level"); if (!v) return 2; jit_level_arg = v; }
        else if (a == "--jit-map") { const char* v = need("--jit-map"); if (!v) return 2; jit_map_out = v; }   // at the end: "address size name" of every JIT function (to read an instruction counter by function)
        else if (a == "--prof") { const char* v = need("--prof"); if (!v) return 2; prof_out = v; }
        else if (a == "--wasm-check") wasm_check = true;   // after the load: print what the WebAssembly emitter makes of the cart, then stop
        else if (a == "--wasm-out") { const char* v = need("--wasm-out"); if (!v) return 2; wasm_out = v; wasm_check = true; }
        else if (a == "--timing") timing = true;
        else if (a == "--test-private-stack") {
#if defined(CONSOLE_RUN_HAS_UCONTEXT)
            private_stack = true;
#else
            std::fprintf(stderr, "console_run: --test-private-stack is only available on Linux and macOS\n");
            return 2;
#endif
        }
        else if (a == "--dump-lit") dump_lit = true;
        else if (a == "--interp-audit") { interp_audit = true; ember::interp_set_audit_for_test(true); }   // check what the interpreter's decoder makes of every function that runs (exit 99)
        else if (a == "--interp-fault") { const char* v = need("--interp-fault"); if (!v) return 2; ember::interp_set_fault_for_test(std::atoi(v)); }
        else if (a == "--quiet") quiet = true;
        else if (!a.empty() && a[0] == '-') { std::fprintf(stderr, "console_run: unknown option %s\n", a.c_str()); usage(); return 2; }
        else if (cart.empty()) cart = a;
        else { usage(); return 2; }
    }
    if (cart.empty() || ticks < 0 || ticks > 100000000) { usage(); return 2; }
    if (!dumps.empty() && out_dir.empty()) { std::fprintf(stderr, "console_run: --dump needs --out DIR\n"); return 2; }
    if (dump_lit && dumps.empty()) { std::fprintf(stderr, "console_run: --dump-lit needs --dump\n"); return 2; }
    int backend = 0;   // 0 auto (the default, like the native frontends), 1 interpreter
    bool require_jit = false;
    if (backend_arg == "interp") backend = 1;
    else if (backend_arg.empty() || backend_arg == "auto") backend = 0;
    else if (backend_arg == "jit") { backend = 0; require_jit = true; }
    else { std::fprintf(stderr, "console_run: --backend wants interp, auto or jit (got %s)\n", backend_arg.c_str()); return 2; }
    if (!prof_out.empty() && !prof::supported()) { std::fprintf(stderr, "console_run: --prof needs Linux\n"); return 2; }
    std::map<int, ember::console::ScriptFrame> script;
    if (!parse_input(input, &script)) { std::fprintf(stderr, "console_run: bad --input\n"); return 2; }
    std::string src, swap_src;
    int swap_tick = -1;
    if (!read_file(cart, &src)) { std::fprintf(stderr, "console_run: cannot read %s\n", cart.c_str()); return 2; }
    if (!swap_arg.empty()) {
        const size_t at = swap_arg.rfind('@');
        if (at == std::string::npos) { usage(); return 2; }
        swap_tick = int(std::strtol(swap_arg.substr(at + 1).c_str(), nullptr, 10));
        if (!read_file(swap_arg.substr(0, at), &swap_src)) { std::fprintf(stderr, "console_run: cannot read swap file\n"); return 2; }
    }

    if (!saves_in.empty() && !read_saves_in(saves_in)) {
        std::fprintf(stderr, "console_run: cannot read --saves-in %s (want whitespace-separated decimal integers)\n", saves_in.c_str());
        usage();
        return 2;
    }
    ec_set_seed(int(uint32_t(seed)));
    ec_set_backend(backend);
    if (!jit_level_arg.empty() && ec_set_codegen_spec(jit_level_arg.c_str()) != 0) return 2;   // the flag beats EMBER_JIT_LEVEL
    // --backend jit: a module that is not on the JIT is a failure (exit 3, with the reason). With auto the
    // backend is reported on stderr only, so stdout is the same on every backend.
    auto check_backend = [&](const char* what) -> bool {
        if (backend != 0) return true;
        if (ec_stat(16) != 0) {
            std::fprintf(stderr, "backend: jit-%s level %s\n", ec_stat(16) == 2 ? "arm64" : "x64", ec_stat(19) == 3 ? "custom" : std::to_string(ec_stat(19)).c_str());
            return true;
        }
        std::fprintf(stderr, "backend: interpreter (%s)\n", ec_backend_reason());
        if (require_jit) {
            std::fprintf(stderr, "console_run: --backend jit: %s fell back to the interpreter\n", what);
            return false;
        }
        return true;
    };
    // Calls of a JIT module that ran on the interpreter because the per-call stack check failed (a private or much
    // deeper stack). Reported on stderr; with --backend jit it is a failure (exit 3), so a "JIT" timing or comparison
    // never silently measures the interpreter.
    auto fallback_exit = [&](int code) -> int {
        const uint64_t n = ember::console::debug::jit_call_fallbacks();
        if (n == 0) return code;
        std::fprintf(stderr, "backend: interpreter (%llu calls fell back: %s)\n", static_cast<unsigned long long>(n),
                     ember::console::debug::jit_call_fallback_reason());
        if (!require_jit) return code;
        std::fprintf(stderr, "console_run: --backend jit: %llu calls ran on the interpreter\n", static_cast<unsigned long long>(n));
        return 3;
    };
    int rc = 0;
    if (!load_source(src, 0, &rc)) { std::fprintf(stderr, "console_run: source too large\n"); return 2; }
    std::printf("load rc=%d build=%d entry_units=%d\n", rc, ec_stat(10), ec_stat(13));
    std::fwrite(ec_diag_ptr(), 1, size_t(ec_diag_len()), stdout);
    print_log(0, quiet);
    if (rc == -1) return 2;
    if (interp_audit) {
        int functions = 0;
        const std::vector<std::string> left = ember::console::debug::interp_canonical(&functions);
        std::printf("INTERP functions=%d canonical=%d\n", functions, int(left.size()));
        for (const std::string& l : left) std::printf("INTERP canonical %s\n", l.c_str());
    }
    if (wasm_check) {   // exit 0 compiled, 4 refused: the census of the bundled carts (tools/perf/test_cart_wasm_check.sh)
        const std::string rep = ec_wasm_check(wasm_out.c_str());
        std::fputs(rep.c_str(), stdout);
        return rep.rfind("COMPILED", 0) == 0 ? 0 : 4;
    }
    if (!check_backend("the cart")) return 3;

    // --audio: one line per record, "t,wave,f0,f1,ms,vol,M|C" (music or cart; t = 0 for the @entry window, -T for a
    // --swap load at tick T); a tick whose music records carry lane bits (bits 22-23) is preceded by an "F,t,24 ints" line, the
    // ec_audio_filters() table. The summary hashes the t >= 1 records as "t,wave,f0,f1,ms,vol\n". "wave" is field 0 as
    // queued: bits 0-2 the wave, higher bits the lead's slide flags (plan_MUSIC_SLIDE 5).
    std::string a_file, a_music, a_cart, trace_text;
    int a_max = 0, a_mmax = 0, a_cmax = 0;
    long a_nm = 0, a_nc = 0;
    int32_t last_mix[16] = {};
    auto audio_window = [&](int t) {
        const int n = ec_audio_count(), mf = ec_audio_music();
        const int32_t* q = ec_audio_ptr();
        if (t >= 1) {
            a_max = std::max(a_max, n);
            a_mmax = std::max(a_mmax, n - mf);
            a_cmax = std::max(a_cmax, mf);
        }
        {   // the music's filter settings of this tick, only when a record carries lane bits: "F,t,<3 rows of 8>"
            bool lane = false;
            for (int r = mf; r < n; ++r) if ((q[r * 5] >> 22) & 3) lane = true;
            if (lane && t >= 1) {
                const int32_t* f = ec_audio_filters();
                a_file += "F," + std::to_string(t);
                for (int k = 0; k < 24; ++k) a_file += "," + std::to_string(f[k]);
                a_file += "\n";
            }
        }
        if (audio_mix && t >= 1) {   // --audio-mix: "X,t,<16 ints>", ec_audio_mix() in every tick in which it changed (pocket_sound_cost reads it)
            const int32_t* x = ec_audio_mix();
            if (std::memcmp(x, last_mix, sizeof last_mix) != 0) {
                std::memcpy(last_mix, x, sizeof last_mix);
                a_file += "X," + std::to_string(t);
                for (int k = 0; k < 16; ++k) a_file += "," + std::to_string(x[k]);
                a_file += "\n";
            }
        }
        for (int r = 0; r < n; ++r) {
            char line[96];
            const int len = std::snprintf(line, sizeof line, "%d,%d,%d,%d,%d,%d", t, q[r * 5], q[r * 5 + 1], q[r * 5 + 2],
                                          q[r * 5 + 3], q[r * 5 + 4]);
            a_file.append(line, size_t(len));
            a_file += r >= mf ? ",M\n" : ",C\n";
            if (t >= 1) {
                (r >= mf ? a_music : a_cart).append(line, size_t(len));
                (r >= mf ? a_music : a_cart) += '\n';
                (r >= mf ? a_nm : a_nc) += 1;
            }
        }
    };
    auto write_audio = [&]() {
        FILE* af = std::fopen(audio_out.c_str(), "wb");
        if (!af || std::fwrite(a_file.data(), 1, a_file.size(), af) != a_file.size())
            std::fprintf(stderr, "console_run: cannot write --audio %s\n", audio_out.c_str());
        if (af) std::fclose(af);
        std::printf("audio music=%ld music_fnv=%08x cart=%ld cart_fnv=%08x max_tick=%d max_music=%d max_cart=%d\n", a_nm,
                    fnv(reinterpret_cast<const uint8_t*>(a_music.data()), a_music.size()), a_nc,
                    fnv(reinterpret_cast<const uint8_t*>(a_cart.data()), a_cart.size()), a_max, a_mmax, a_cmax);
    };
    if (rc == -2 && ec_stat(12) != 0) {   // a trap in @entry: the audio file still holds the load window
        std::printf("TRAP t0 %s\n", last_trap_record().c_str());
        write_saves_out(saves_out);
        if (!audio_out.empty()) {
            audio_window(0);
            write_audio();
        }
        return fallback_exit(70);
    }
    if (!audio_out.empty()) audio_window(0);
    ember::console::ScriptFrame cur;
    long long sum_units = 0, max_units = 0, audio_total = 0;
    uint32_t units_fnv = 2166136261u;   // FNV-1a over every tick's units (4 bytes each), printed with a block world's hash
    int ran = 0, exit_code = 0;
    size_t next_dump = 0;
    int last_tick = 0, last_watch = -1;
    std::sort(dumps.begin(), dumps.end());
    std::vector<double> tick_ms;
    std::vector<long long> tick_units;     // per tick, for the COST line (the p99 tick's estimated milliseconds)
    if (timing) tick_ms.reserve(size_t(ticks));
    if (ticks > 0) tick_units.reserve(size_t(ticks));
    if (!prof_out.empty()) prof::start();
    for (int t = 1; t <= ticks; ++t) {
        auto it = script.find(t);
        if (it != script.end()) cur = it->second;
        if (t == swap_tick) {
            int src_rc = 0;
            if (!load_source(swap_src, 0, &src_rc)) { std::fprintf(stderr, "console_run: swap source too large\n"); return 2; }
            std::printf("SWAP t%d rc=%d kept=%d added=%d reset=%d\n", t, src_rc, ec_stat(7), ec_stat(8), ec_stat(9));
            std::fwrite(ec_diag_ptr(), 1, size_t(ec_diag_len()), stdout);
            print_log(t, quiet);
            if (src_rc != -1 && !check_backend("the swapped cart")) { exit_code = 3; break; }
            if (!audio_out.empty()) audio_window(-t);
            if (src_rc == -2 && ec_stat(12) != 0) {
                std::printf("TRAP t%d %s\n", t, last_trap_record().c_str());
                exit_code = 70;
                break;
            }
        }
        const auto pt0 = std::chrono::steady_clock::now();
#if defined(CONSOLE_RUN_HAS_UCONTEXT)
        const int trc = private_stack ? tick_on_private_stack(cur.mask, cur.axes)
                                      : ec_tick_ex(cur.mask, cur.axes[0], cur.axes[1], cur.axes[2], cur.axes[3]);
#else
        const int trc = ec_tick_ex(cur.mask, cur.axes[0], cur.axes[1], cur.axes[2], cur.axes[3]);
#endif
        if (timing) tick_ms.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - pt0).count());
        ++ran;
        last_tick = t;
        const int u = ec_stat(1);
        for (int b = 0; b < 4; ++b) { units_fnv ^= uint32_t(u >> (8 * b)) & 255u; units_fnv *= 16777619u; }
        sum_units += u;
        tick_units.push_back(u);
        max_units = std::max<long long>(max_units, u);
        audio_total += ec_audio_count();
        if (!trace_out.empty()) {
            char line[64];
            std::snprintf(line, sizeof line, "%d %d %08x %08x\n", t, u, fnv(ec_framebuffer(), size_t(ec_width()) * size_t(ec_height())),
                          fnv(reinterpret_cast<const uint8_t*>(ec_audio_ptr()), size_t(ec_audio_count()) * 5 * sizeof(int32_t)));
            trace_text += line;
        }
        if (!audio_out.empty()) audio_window(t);
        print_log(t, quiet);
        if (trc == 1) {
            std::printf("TRAP t%d %s\n", t, last_trap_record().c_str());
            exit_code = 70;
            break;
        }
        bool dump_now = false;
        while (next_dump < dumps.size() && dumps[next_dump] < t) ++next_dump;
        if (next_dump < dumps.size() && dumps[next_dump] == t) {
            std::printf("dump t=%d fnv=%08x\n", t, fnv(ec_framebuffer(), size_t(ec_width()) * size_t(ec_height())));
            if (ec_stat(17) != 0) std::printf("dumpvox t=%d world=%08x units=%d\n", t, ec_stat(17), ec_stat(1));   // only with a block world, so other carts print what they always did
            if (!write_ppm(out_dir + "/frame_" + std::to_string(t) + ".ppm"))
                std::fprintf(stderr, "console_run: cannot write the frame to %s\n", out_dir.c_str());
            // The display block (ec_display): printed only when it is not the default, so every existing dump is unchanged.
            const uint8_t* disp = ec_display();
            const uint8_t* plane = disp[2] ? ec_light_plane() : nullptr;
            {
                const std::string line = ember::console::lit::display_line(
                    t, disp, plane ? fnv(plane, size_t(ec_width()) * size_t(ec_height())) : 0u);
                if (!line.empty()) std::printf("%s\n", line.c_str());
            }
            // The 16 colours, printed only when they are not the console's, so every existing dump is unchanged.
            if (!ember::console::debug::palette_is_console()) {
                uint8_t both[96];
                std::memcpy(both, ec_palette_rgba(), 64);
                std::memcpy(both + 64, ec_palette_glow(), 32);
                std::printf("palette t=%d fnv=%08x\n", t, fnv(both, sizeof both));
            }
            if (dump_lit && !write_lit_ppm(out_dir + "/lit_" + std::to_string(t) + ".ppm", disp[1], plane))
                std::fprintf(stderr, "console_run: cannot write the lit frame to %s\n", out_dir.c_str());
            ++next_dump;
            dump_now = true;
        }
        if (!watch_names.empty() && (dump_now || (watch_every > 0 && t % watch_every == 0))) {
            print_watch(t, watch_names);
            last_watch = t;
        }
    }
    if (!watch_names.empty() && last_tick > 0 && last_watch != last_tick) print_watch(last_tick, watch_names);
    write_saves_out(saves_out);
    if (!audio_out.empty()) write_audio();
    if (!trace_out.empty()) {
        FILE* tf = std::fopen(trace_out.c_str(), "wb");
        if (!tf || std::fwrite(trace_text.data(), 1, trace_text.size(), tf) != trace_text.size())
            std::fprintf(stderr, "console_run: cannot write --trace %s\n", trace_out.c_str());
        if (tf) std::fclose(tf);
    }
    if (!jit_map_out.empty()) {
        if (FILE* mf = std::fopen(jit_map_out.c_str(), "w")) {
            const std::string m = ember::console::debug::jit_code_map();
            std::fwrite(m.data(), 1, m.size(), mf);
            std::fclose(mf);
        } else std::fprintf(stderr, "console_run: cannot write --jit-map %s\n", jit_map_out.c_str());
    }
    if (!prof_out.empty() && !prof::stop_and_write(prof_out, ember::console::debug::jit_code_map()))
        std::fprintf(stderr, "console_run: cannot write --prof %s\n", prof_out.c_str());
    if (timing) {
        std::vector<double> v = tick_ms;
        std::sort(v.begin(), v.end());
        double sum = 0;
        int over4 = 0, over16 = 0;
        for (double x : v) { sum += x; over4 += x > 4.0; over16 += x > 16.7; }
        auto pct = [&](double q) { return v.empty() ? 0.0 : v[std::min(v.size() - 1, size_t(q * double(v.size())))]; };
        std::printf("TIMING ticks=%d mean_ms=%.4f p50_ms=%.4f p99_ms=%.4f max_ms=%.4f over16_7=%d\n", ran,
                    v.empty() ? 0.0 : sum / double(v.size()), pct(0.5), pct(0.99), v.empty() ? 0.0 : v.back(), over16);
        std::printf("TIMING2 p999_ms=%.4f over4=%d\n", pct(0.999), over4);
    }
    if (!tick_units.empty()) {
        // COST: what the p99 tick costs at the measured rates (ember_console.hpp: kHandheldNsPerUnit, kBrowserNsPerUnit),
        // from units only, so it is the same on every backend. A frame is kFrameMs; a tick over it drops frames.
        std::sort(tick_units.begin(), tick_units.end());
        const long long p99u = tick_units[std::min(tick_units.size() - 1, size_t(0.99 * double(tick_units.size())))];
        const double hand_ms = double(p99u) * ember::console::kHandheldNsPerUnit / 1e6;
        const double web_ms = double(p99u) * ember::console::kBrowserNsPerUnit / 1e6;
        std::printf("COST p99_units=%lld handheld_ms=%.2f browser_ms=%.2f frame_ms=%.1f budget=%lld\n", p99u, hand_ms, web_ms,
                    ember::console::kFrameMs, (long long)ember::console::kDefaultTickBudget);
        if (hand_ms > ember::console::kFrameMs)
            std::printf("COST-WARN the p99 tick takes about %.1f ms on the handheld: over a frame (%.1f ms)\n", hand_ms, ember::console::kFrameMs);
        if (web_ms > ember::console::kFrameMs)
            std::printf("COST-WARN the p99 tick takes about %.1f ms in the browser: over a frame (%.1f ms)\n", web_ms, ember::console::kFrameMs);
    }
    std::printf("ticks=%d max_units=%lld avg_units=%lld audio=%lld saves0=%d fnv=%08x\n", ran, max_units,
                ran ? sum_units / ran : 0LL, audio_total, int(ec_saves()[0]),
                fnv(ec_framebuffer(), size_t(ec_width()) * size_t(ec_height())));
    if (ec_stat(17) != 0) std::printf("vox world=%08x units_fnv=%08x\n", ec_stat(17), units_fnv);
    return fallback_exit(exit_code);
}
