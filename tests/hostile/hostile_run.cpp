// A program may start with comment lines "//@budget N", "//@setup N", "//@depth N" to set the tick budget, the @entry budget and the call depth limit.
// hostile_run - run many small Ember programs on the interpreter and on the native JIT at several levels in ONE process and compare
// everything a program can show (docs/planning/plan_ARM_SPEED.md section 4.3, the random-program comparison of plan_CONSOLE_JIT.md stage 4).
//
//   hostile_run [--modes i,0,2] [--ticks N] [--digests] [--quiet] [--keep-going] FILE...
//
// FILE holds one program, or many, each started by a line "//@@ NAME" (tests/hostile/gen_hostile.py writes such files). For every program and
// every mode the program is loaded and ticked (no input) until it traps or N ticks have run (default 24). The transcript of a run is: the load
// result and diagnostics, then per tick the units spent, the globals H0..H3 (i64) when the program has them, the log lines (tracen/trace),
// the trap record when the tick trapped (message, line, column) and, at the end, the hash of the screen and of the save slots. Two modes
// must give the SAME transcript. Modes: i = the ThinIR interpreter; 0, 1, 2 = JIT at that level; or option words (forward,operands,...).
// A JIT mode that falls back to the interpreter is counted as "nojit" and not compared.
//
// --exact: no known difference is read as equal (KNOWN-1 below). --strict: a program that does not compile is a failure too. --min-jit P: at least P percent of the JIT runs must really run on the JIT.
// Exit 0 when no program differed, 1 on a difference (the first differing line of each is printed, and the transcripts with --verbose),
// 2 on bad usage. --stats prints one line per program (ticks run, trap record). --digests prints "DIGEST NAME HASH" for every program (the hash of the interpreter's transcript) so two builds (x64 and
// arm64) can be compared by diff.
#include "ember_console.hpp"
#include "thin_interp.hpp"
#include "thin_lower.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#if !defined(_WIN32)
#include <csignal>
#include <unistd.h>
#endif

namespace dbg = ember::console::debug;

namespace {

struct Program {
    std::string name, src;
};

uint64_t fnv64(const std::string& s) {
    uint64_t h = 14695981039346656037ULL;
    for (unsigned char c : s) { h ^= c; h *= 1099511628211ULL; }
    return h;
}

bool read_all(const char* path, std::string* out) {
    FILE* f = std::fopen(path, "rb");
    if (!f) return false;
    char buf[65536];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) out->append(buf, n);
    std::fclose(f);
    return true;
}

void split_programs(const std::string& text, const std::string& dflt, std::vector<Program>* out) {
    size_t i = 0;
    Program cur;
    bool have = false;
    while (i <= text.size()) {
        size_t e = text.find('\n', i);
        const bool last = e == std::string::npos;
        if (last) e = text.size();
        const std::string line = text.substr(i, e - i);
        if (line.rfind("//@@ ", 0) == 0) {
            if (have) out->push_back(cur);
            cur = Program{line.substr(5), ""};
            have = true;
        } else {
            if (!have) { cur = Program{dflt, ""}; have = true; }
            cur.src += line;
            if (!last) cur.src += '\n';
        }
        if (last) break;
        i = e + 1;
    }
    if (have && !cur.src.empty()) out->push_back(cur);
}

std::string esc(const std::string& s) {
    std::string r;
    for (unsigned char c : s) {
        if (c == '\n') r += "\\n";
        else if (c < 32 || c > 126) { char b[8]; std::snprintf(b, sizeof b, "\\x%02x", c); r += b; }
        else r += char(c);
    }
    return r;
}

bool g_past_trap = false;   // --past-trap: the ticks go on after a trap (what a host does that keeps a cart running), every tick in the transcript
bool g_exact = false;  // accepted and ignored: messages are always compared exactly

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

struct Run {
    std::string transcript;
    bool nojit = false;   // a JIT mode that ended up on the interpreter
    bool trapped = false;
    std::string trap;   // the trap record, "" when the program ran to the end
    bool loaded = false;
    int ticks = 0;
    std::string why;
    bool no_units = false;   // a "poison:" mode: its transcript has no units
};

// The transcript without its unit counts (" u=N" of a tick, "entry_units=N" of the load).
std::string without_units(const std::string& t) {
    std::string o;
    for (size_t i = 0; i < t.size();) {
        const bool tick = t.compare(i, 3, " u=") == 0, load = t.compare(i, 12, "entry_units=") == 0;
        if (!tick && !load) { o += t[i++]; continue; }
        i += tick ? 3 : 12;
        o += tick ? " u=" : "entry_units=";
        while (i < t.size() && t[i] >= '0' && t[i] <= '9') ++i;
        o += '0';
    }
    return o;
}

uint64_t g_unforced_retries = 0;   // functions the sharing check sent back outside a "retry:" mode

// A mode may carry a control of the statement scopes in front (src/thin_lower.hpp): "ns:" lowers with every temporary in its own
// bytes, "retry:" sends every function through the second lowering, "poison:" writes over the bytes of a scope when it closes (the
// units change, so they are left out of that transcript), "fault1:" is the deliberate fault. `ns:i`, `poison:2`, `retry:0` ...
Run run_one(const Program& p, const std::string& full_mode, int ticks) {
    Run r;
    std::string mode = full_mode;
    ember::g_thin_lower_no_share = false;
    ember::g_thin_lower_fault = 0;
    bool no_units = false;
    if (mode.rfind("ns:", 0) == 0) { ember::g_thin_lower_no_share = true; mode = mode.substr(3); }
    else if (mode.rfind("retry:", 0) == 0) { ember::g_thin_lower_fault = 2; mode = mode.substr(6); }
    else if (mode.rfind("poison:", 0) == 0) { ember::g_thin_lower_fault = 3; no_units = true; mode = mode.substr(7); }
    else if (mode.rfind("fault1:", 0) == 0) { ember::g_thin_lower_fault = 1; mode = mode.substr(7); }
    struct Restore {
        uint64_t before = ember::g_thin_lower_retried_fns.load();
        bool forced = ember::g_thin_lower_fault == 2;
        ~Restore() {
            if (!forced) g_unforced_retries += ember::g_thin_lower_retried_fns.load() - before;
            ember::g_thin_lower_no_share = false; ember::g_thin_lower_fault = 0;
        }
    } restore;
    r.no_units = no_units;
    const bool interp = mode == "i";
    ec_set_seed(1234);
    // "//@budget N", "//@setup N" and "//@depth N" lines in the program set the limits of this program (the console's own defaults otherwise)
    long long budget = ember::console::kDefaultTickBudget, setup = ember::console::kDefaultSetupBudget, depth = ember::console::kDefaultMaxDepth;
    for (size_t at = 0; (at = p.src.find("//@", at)) != std::string::npos; at += 3) {
        long long v = 0;
        if (std::sscanf(p.src.c_str() + at, "//@budget %lld", &v) == 1) budget = v;
        else if (std::sscanf(p.src.c_str() + at, "//@setup %lld", &v) == 1) setup = v;
        else if (std::sscanf(p.src.c_str() + at, "//@depth %lld", &v) == 1) depth = v;
    }
    ec_set_limits(int(budget), int(setup), int(depth));
    ec_set_backend(interp ? 1 : 0);
    if (!interp && ec_set_codegen_spec(mode.c_str()) != 0) { r.transcript = "BAD MODE\n"; return r; }
    dbg::reset_jit_call_fallbacks();
    int rc = 0;
    {
        char* buf = ec_src_buffer(int(p.src.size()));
        if (!buf) { r.transcript = "SOURCE TOO LARGE\n"; return r; }
        std::memcpy(buf, p.src.data(), p.src.size());
        rc = ec_load(int(p.src.size()), 1);   // cold: no state kept from the program before
    }
    char line[256];
    std::snprintf(line, sizeof line, "load rc=%d entry_units=%d\n", rc, no_units ? 0 : ec_stat(13));
    r.transcript += line;
    r.transcript += std::string(ec_diag_ptr(), size_t(ec_diag_len()));
    r.loaded = rc != -1;
    if (rc == -1) return r;
    if (!interp && ec_stat(16) == 0) { r.nojit = true; r.why = ec_backend_reason(); }
    // the mode that was asked for must be the mode that ran: an ignored level or a JIT under "i" must not pass as "equal"
    if (interp && ec_stat(16) != 0) r.transcript += "MODE MISMATCH: the interpreter was asked for and the JIT ran\n";
    if (!interp && ec_stat(16) != 0) {
        const int want = (mode == "0" || mode == "1" || mode == "2") ? mode[0] - 0x30 : mode == "none" ? 0 : 3;   // 3 = a list of option words
        if (ec_stat(19) != want) {
            std::snprintf(line, sizeof line, "MODE MISMATCH: level %d was asked for and the JIT ran at level %d\n", want, ec_stat(19));
            r.transcript += line;
        }
    }
    auto globals = [&](std::string* o) {
        static const char* names[] = {"H0", "H1", "H2", "H3"};
        for (const char* n : names) {
            int64_t v = 0;
            if (dbg::read_global_i64(n, &v)) { std::snprintf(line, sizeof line, " %s=%lld", n, (long long)v); *o += line; }
        }
    };
    auto drain_log = [&](std::string* o) {
        const int n = ec_log_len();
        if (n > 0) { *o += " log=" + esc(std::string(ec_log_ptr(), size_t(n))); }
        ec_log_clear();
    };
    if (rc == -2 && ec_stat(12) != 0) {
        r.transcript += "TRAP t0 " + last_trap_record() + "\n";
        r.trapped = true;
        return r;
    }
    ec_log_clear();
    for (int t = 1; t <= ticks; ++t) {
        const int trc = ec_tick_ex(0, 0, 0, 0, 0);
        ++r.ticks;
        std::snprintf(line, sizeof line, "t%d u=%d", t, no_units ? 0 : ec_stat(1));
        r.transcript += line;
        globals(&r.transcript);
        drain_log(&r.transcript);
        r.transcript += "\n";
        if (trc == 1) {
            r.trap = last_trap_record();
            r.transcript += "TRAP t" + std::to_string(t) + " " + r.trap + "\n";
            r.trapped = true;
            if (!g_past_trap) break;
        }
    }
    uint32_t fh = 2166136261u;
    const uint8_t* fb = ec_framebuffer();
    for (size_t i = 0, n = size_t(ec_width()) * size_t(ec_height()); i < n; ++i) { fh ^= fb[i]; fh *= 16777619u; }
    const int32_t* sv = ec_saves();
    for (int i = 0; i < ec_save_count(); ++i) { fh ^= uint32_t(sv[i]); fh *= 16777619u; }
    std::snprintf(line, sizeof line, "end fb+saves=%08x\n", fh);
    r.transcript += line;
    if (!interp && !r.nojit && dbg::jit_call_fallbacks() != 0) { r.nojit = true; r.why = "per-call fallback"; }
    return r;
}

std::string first_diff(const std::string& a, const std::string& b) {
    size_t i = 0, j = 0;
    int ln = 1;
    while (true) {
        size_t ea = a.find('\n', i), eb = b.find('\n', j);
        const std::string la = a.substr(i, ea == std::string::npos ? std::string::npos : ea - i);
        const std::string lb = b.substr(j, eb == std::string::npos ? std::string::npos : eb - j);
        if (la != lb) return "line " + std::to_string(ln) + ":\n    < " + la + "\n    > " + lb;
        if (ea == std::string::npos || eb == std::string::npos) return "same lines, different length";
        i = ea + 1; j = eb + 1; ++ln;
    }
}

#if !defined(_WIN32)
const char* g_current = "";
void on_alarm(int) {
    const char m[] = "HANG: a program did not finish in time: ";
    (void)!write(2, m, sizeof m - 1);
    (void)!write(2, g_current, std::strlen(g_current));
    (void)!write(2, "\n", 1);
    _exit(3);
}
#endif

}  // namespace

int main(int argc, char** argv) {
    std::vector<std::string> modes = {"i", "0", "2"};
    std::vector<std::string> files;
    int ticks = 24;
    bool digests = false, verbose = false, quiet = false, stats = false, transcripts = false, strict = false;
    bool need_shared = false;   // --need-shared: fail unless functions were lowered with shared statement scopes and none was sent back
    int min_jit = 0;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--modes" && i + 1 < argc) {
            modes.clear();
            std::string s = argv[++i];
            size_t k = 0;
            // option words contain commas, so modes are separated by '/' when a word list is wanted: "i/0/forward,index"
            const char sep = s.find('/') != std::string::npos ? '/' : ',';
            while (k <= s.size()) {
                size_t e = s.find(sep, k);
                if (e == std::string::npos) e = s.size();
                modes.push_back(s.substr(k, e - k));
                k = e + 1;
            }
        } else if (a == "--ticks" && i + 1 < argc) ticks = std::atoi(argv[++i]);
        else if (a == "--digests") digests = true;
        else if (a == "--verbose") verbose = true;
        else if (a == "--stats") stats = true;
        else if (a == "--need-shared") need_shared = true;
        else if (a == "--past-trap") g_past_trap = true;
        else if (a == "--strict") strict = true;
        else if (a == "--exact") g_exact = true;
        else if (a == "--interp-audit") ember::interp_set_audit_for_test(true);                                    // check what the interpreter's decoder makes of every function
        else if (a == "--interp-fault" && i + 1 < argc) ember::interp_set_fault_for_test(std::atoi(argv[++i]));   // a deliberate fault in the decoder: a difference must be found
        else if (a == "--min-jit" && i + 1 < argc) min_jit = std::atoi(argv[++i]);
        else if (a == "--transcripts") transcripts = true;
        else if (a == "--quiet") quiet = true;
        else if (!a.empty() && a[0] == '-') { std::fprintf(stderr, "hostile_run: unknown option %s\n", a.c_str()); return 2; }
        else files.push_back(a);
    }
    if (files.empty() || modes.size() < 1) {
        std::fprintf(stderr, "usage: hostile_run [--modes i,0,2 | i/0/forward,index] [--ticks N] [--exact] [--digests] [--stats] [--transcripts] [--verbose] [--quiet] [--need-shared] [--past-trap] [--interp-audit] [--interp-fault N] FILE...\n");
        return 2;
    }
    std::vector<Program> progs;
    for (const std::string& f : files) {
        std::string text;
        if (!read_all(f.c_str(), &text)) { std::fprintf(stderr, "hostile_run: cannot read %s\n", f.c_str()); return 2; }
        split_programs(text, f, &progs);
    }
#if !defined(_WIN32)
    std::signal(SIGALRM, on_alarm);
#endif
    int diffs = 0, nojit = 0, traps = 0, bad = 0, ran = 0, jit_runs = 0;
    for (const Program& p : progs) {
#if !defined(_WIN32)
        g_current = p.name.c_str();
        alarm(120);
#endif
        std::vector<Run> runs;
        for (const std::string& m : modes) runs.push_back(run_one(p, m, ticks));
#if !defined(_WIN32)
        alarm(0);
#endif
        ++ran;
        const Run& base = runs[0];
        if (!base.loaded) {
            ++bad;
            if (verbose) std::printf("INVALID %s: %s", p.name.c_str(), base.transcript.substr(base.transcript.find('\n') + 1).c_str());
        }
        if (base.trapped) ++traps;
        if (stats) std::printf("STAT %s ticks=%d trap=%s\n", p.name.c_str(), base.ticks, base.trap.empty() ? "none" : esc(base.trap).c_str());
        if (transcripts) std::printf("--- %s\n%s", p.name.c_str(), base.transcript.c_str());
        if (digests) std::printf("DIGEST %s %016llx\n", p.name.c_str(), (unsigned long long)fnv64(base.transcript));
        bool any = false;
        for (size_t k = 1; k < runs.size(); ++k) {
            if (modes[k] != "i") ++jit_runs;
            if (runs[k].nojit) { ++nojit; if (verbose) std::printf("NOJIT %s mode %s: %s\n", p.name.c_str(), modes[k].c_str(), runs[k].why.c_str()); continue; }
            const std::string want = runs[k].no_units ? without_units(base.transcript) : base.transcript;
            if (runs[k].transcript != want) {
                any = true;
                std::printf("DIFF %s: mode %s differs from mode %s, %s\n", p.name.c_str(), modes[k].c_str(), modes[0].c_str(),
                            first_diff(base.transcript, runs[k].transcript).c_str());
                if (verbose) std::printf("--- %s\n%s--- %s\n%s", modes[0].c_str(), base.transcript.c_str(), modes[k].c_str(), runs[k].transcript.c_str());
            }
        }
        if (any) ++diffs;
        std::fflush(stdout);
    }
    if (!quiet || diffs)
        std::printf("SCOPES shared_fns=%llu retried_fns=%llu (unforced %llu) scopes=%llu\n", (unsigned long long)ember::g_thin_lower_shared_fns.load(),
                    (unsigned long long)ember::g_thin_lower_retried_fns.load(), (unsigned long long)g_unforced_retries,
                    (unsigned long long)ember::g_thin_lower_scopes.load());
    if (!quiet || diffs) std::printf("SUMMARY programs=%d diffs=%d traps=%d invalid=%d nojit_runs=%d modes=%zu\n", ran, diffs, traps, bad, nojit, modes.size());
    if (diffs) return 1;
    if (need_shared && (ember::g_thin_lower_shared_fns.load() == 0 || g_unforced_retries != 0)) {
        std::printf("FAIL: the statement scopes were not shared as expected (see the SCOPES line)\n");
        return 1;
    }
    if (strict && bad) { std::printf("FAIL: %d programs did not compile (a generator bug)\n", bad); return 1; }
    if (min_jit > 0 && nojit * 100 > jit_runs * (100 - min_jit)) {
        std::printf("FAIL: %d of %d JIT runs fell back to the interpreter (at most %d%% allowed)\n", nojit, jit_runs, 100 - min_jit);
        return 1;
    }
    return 0;
}
