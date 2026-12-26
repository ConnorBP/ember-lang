// jit_level_test.cpp - the code generation levels of the native JIT (docs/planning/plan_ARM_SPEED.md section 4).
//
//   * Level 0 is today's code byte for byte: the machine code of every bundled cart, for both emitters, is compared with a digest
//     recorded from the emitters before any level existed (jit_level0_golden.txt). The digest is the same on every host
//     (ec debug::jit_emit_digest: fixed addresses, fixup cells zeroed), so this runs everywhere, in the emulator too.
//   * A higher level changes the code (otherwise the switch would do nothing), and the same level twice gives the same bytes.
//   * The switch itself: levels, option words, the words that are refused, the order flag > EMBER_JIT_LEVEL > build default,
//     ec_set_codegen_level / ec_set_codegen_spec and ec_stat(19) on a host with a JIT.
//
//   jit_level_test [--no-share] [--golden FILE] [--update] [--fns CART x64|arm64 [SPEC]]
//     --update rewrites the golden file (only to record a deliberate change of level 0); --fns prints the digest of every function of one cart
//     (to find which function changed) and exits
#include "codegen.hpp"
#include "thin_lower.hpp"
#include "ember_console.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#if defined(_WIN32)
#include <stdlib.h>
static void set_env(const char* k, const char* v) { _putenv_s(k, v ? v : ""); }
#else
static void set_env(const char* k, const char* v) {
    if (v) setenv(k, v, 1);
    else unsetenv(k);
}
#endif

namespace dbg = ember::console::debug;

static int g_fail = 0, g_pass = 0;
static void check(bool c, const std::string& m) {
    if (c) { ++g_pass; return; }
    ++g_fail;
    std::fprintf(stderr, "FAIL: %s\n", m.c_str());
}

static std::string src_hash(const char* p, int n) {   // FNV-1a 64 of a cart's source: a changed cart is a new test input, not a failure
    uint64_t h = 14695981039346656037ULL;
    for (int i = 0; i < n; ++i) { h ^= uint8_t(p[i]); h *= 1099511628211ULL; }
    char b[24];
    std::snprintf(b, sizeof b, "%016llx", static_cast<unsigned long long>(h));
    return b;
}

static std::string first_line(const std::string& s) { return s.substr(0, s.find('\n')); }

static int load_cart(int i) {
    const int len = ec_cart_src_len(i);
    char* buf = ec_src_buffer(len);
    if (!buf) return -1;
    std::memcpy(buf, ec_cart_src_ptr(i), size_t(len));
    return ec_load(len, 1);
}

static bool ctx_has(const ember::CodeGenCtx& c, int lv) {   // the switches of a level: six at level 1, and cold from level 2
    const auto& a = c.audio;
    const bool on = lv >= 1;
    return a.forward == on && a.operands == on && a.cmp_branch == on && a.index == on && a.layout == on && a.frame_sp == on &&
           a.cold == (lv >= 2) && a.norm == (lv >= 2) && a.divc == (lv >= 2) && a.intidx == (lv >= 2) && a.direct == (lv >= 2) && a.nodepth == (lv >= 2) && a.regs == (lv >= 2) && a.consts == (lv >= 2) && a.boolbr == (lv >= 2) && a.mathops == (lv >= 2);
}

int main(int argc, char** argv) {
    std::string golden_path =
#if defined(EMBER_JIT_GOLDEN)
        EMBER_JIT_GOLDEN;
#else
        "console/tests/jit_level0_golden.txt";
#endif
    bool update = false;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--fns") && i + 2 < argc) {
            const std::string want = argv[i + 1];
            ec_set_backend(1);
            for (int c = 0; c < ec_cart_count(); ++c)
                if (std::string(ec_cart_name_ptr(c), size_t(ec_cart_name_len(c))) == want && load_cart(c) == 0) {
                    std::fputs(dbg::jit_emit_digest(!std::strcmp(argv[i + 2], "arm64") ? 2 : 1, i + 3 < argc ? argv[i + 3] : nullptr).c_str(), stdout);
                    return 0;
                }
            std::fprintf(stderr, "no such cart: %s\n", want.c_str());
            return 2;
        }
        if (!std::strcmp(argv[i], "--no-share")) { ember::g_thin_lower_no_share = true; continue; }   // the frames as they were before list and map statements shared their bytes
        if (!std::strcmp(argv[i], "--update")) update = true;
        else if (!std::strcmp(argv[i], "--golden") && i + 1 < argc) golden_path = argv[++i];
    }

    // ---- the switch, pure ----
    {
        using namespace ember;
        CodeGenCtx c;
        check(ctx_has(c, 0), "a fresh context has every option off");
        for (int lv = 0; lv <= 2; ++lv) {
            c.audio.inline_samples = true;   // a level never touches it
            set_codegen_level(c, lv);
            check(ctx_has(c, lv), "set_codegen_level(" + std::to_string(lv) + ") sets exactly that level's options");
            check(c.audio.inline_samples, "set_codegen_level leaves inline_samples alone");
            c.audio.inline_samples = false;
        }
        set_codegen_level(c, 2);
        set_codegen_level(c, 0);
        check(ctx_has(c, 0), "level 0 after level 2 clears everything");
        set_codegen_level(c, 7);
        check(ctx_has(c, 0), "a level outside 0..2 is level 0");

        int lv = -1;
        std::string err;
        CodeGenCtx d;
        check(apply_codegen_spec(d, "2", &lv, &err) && lv == 2 && ctx_has(d, 2), "spec '2'");
        check(apply_codegen_spec(d, " 1 ", &lv, &err) && lv == 1 && ctx_has(d, 1), "spec ' 1 ' (blanks are trimmed)");
        check(apply_codegen_spec(d, "none", &lv, &err) && lv == 0 && ctx_has(d, 0), "spec 'none' is level 0");
        check(apply_codegen_spec(d, "", &lv, &err) && lv == 0 && ctx_has(d, 0), "an empty spec is level 0");
        check(apply_codegen_spec(d, "forward,operands,cmpbr,index,layout,framesp", &lv, &err) && lv == 1 && ctx_has(d, 1),
              "all six words are level 1");
        check(apply_codegen_spec(d, "cmp_branch,layout", &lv, &err) && lv == kCodegenLevelCustom && d.audio.cmp_branch && d.audio.layout &&
                  !d.audio.forward && !d.audio.operands && !d.audio.index && !d.audio.frame_sp,
              "two words are a custom list, with the long spelling too");
        d.audio.inline_samples = true;
        apply_codegen_spec(d, "forward", &lv, &err);
        check(d.audio.inline_samples, "a list leaves inline_samples alone");
        CodeGenCtx keep;
        keep.audio.forward = true;
        for (const char* bad : {"3", "-1", "samples", "forward,samples", "passes", "regalloc", "inline", "p:dce", "default", "forwrad", "forward;index"}) {
            err.clear();
            const bool ok = apply_codegen_spec(keep, bad, &lv, &err);
            check(!ok && !err.empty() && keep.audio.forward && !keep.audio.index, std::string("spec '") + bad + "' is refused and leaves the context alone");
        }

        set_env("EMBER_JIT_LEVEL", nullptr);
        check(resolve_codegen_spec(nullptr) == std::to_string(int(EMBER_JIT_LEVEL_DEFAULT_FOR_TEST)), "no flag, no variable: the build's default");
        set_env("EMBER_JIT_LEVEL", "1");
        check(resolve_codegen_spec(nullptr) == "1", "the variable beats the default");
        check(resolve_codegen_spec("") == "1", "an empty flag is no flag");
        check(resolve_codegen_spec("2") == "2", "the flag beats the variable");
        set_env("EMBER_JIT_LEVEL", "");
        check(resolve_codegen_spec(nullptr) == std::to_string(int(EMBER_JIT_LEVEL_DEFAULT_FOR_TEST)), "an empty variable is no variable");
        set_env("EMBER_JIT_LEVEL", nullptr);
        check(std::string(codegen_level_name(0)) == "0" && std::string(codegen_level_name(2)) == "2" &&
                  std::string(codegen_level_name(kCodegenLevelCustom)) == "custom",
              "level names");
    }

    // ---- the entry points ----
    check(ec_set_codegen_spec("samples") == -1, "ec_set_codegen_spec refuses an audio option");
    check(ec_set_codegen_spec(nullptr) == -1, "ec_set_codegen_spec refuses null");
    check(ec_set_codegen_spec("0") == 0, "ec_set_codegen_spec('0')");
    ec_set_codegen_level(9);   // ignored
    ec_set_codegen_level(0);

    // ---- the machine code of every bundled cart ----
    std::map<std::string, std::string> golden;
    {
        std::ifstream f(golden_path);
        std::string line;
        while (std::getline(f, line)) {
            if (line.empty() || line[0] == '#') continue;
            std::istringstream is(line);
            std::string cart, arch, rest;
            is >> cart >> arch;
            std::getline(is, rest);
            golden[cart + " " + arch] = rest;
        }
    }
    std::string recorded = "# jit_level_test: the machine code of every bundled cart at level 0 (fns, bytes, FNV-1a hash), per emitter.\n"
                           "# Recorded from the emitters before the levels existed; a change here means level 0 is no longer today's code.\n"
                           "# cart arch(x64|arm64) source-hash fns=N bytes=B hash=H   (a cart whose source changed since is skipped: record again with --update)\n";
    const int n = ec_cart_count();
    check(n > 10, "there are bundled carts");
    ec_set_backend(1);   // the digest needs the module, not the JIT: load on the interpreter
    int loaded = 0, verified = 0, changed = 0, unrecorded = 0;
    for (int i = 0; i < n; ++i) {
        const std::string name(ec_cart_name_ptr(i), size_t(ec_cart_name_len(i)));
        if (load_cart(i) != 0) {
            check(false, name + " does not load: " + std::string(ec_diag_ptr(), size_t(ec_diag_len())));   // a bundled game must load; a record without it would hide that
            continue;
        }
        ++loaded;
        const std::string sh = src_hash(ec_cart_src_ptr(i), ec_cart_src_len(i));
        for (int arch = 1; arch <= 2; ++arch) {
            const char* an = arch == 1 ? "x64" : "arm64";
            const std::string key = name + " " + an;
            const std::string d0 = dbg::jit_emit_digest(arch, nullptr);
            const std::string d0b = dbg::jit_emit_digest(arch, "0");
            const std::string d0c = dbg::jit_emit_digest(arch, "0");
            check(!d0.empty() && d0.rfind("error", 0) != 0, key + ": the emitter makes code (" + first_line(d0) + ")");
            check(d0 == d0b && d0b == d0c, key + ": level 0 is the same code every time and with an explicit spec '0'");
            const std::string head = first_line(d0);
            recorded += name + " " + an + " " + sh + " " + head + "\n";
            if (!update) {
                const auto it = golden.find(key);
                if (it == golden.end()) {
                    ++unrecorded;
                } else if (it->second.compare(0, 18, " " + sh + " ") != 0) {
                    ++changed;   // the cart is not the one that was recorded
                } else {
                    ++verified;
                    check(it->second == " " + sh + " " + head,
                          key + ": level 0 is today's code (want" + it->second.substr(17) + ", got " + head + ")");
                }
            }
            const std::string d1 = dbg::jit_emit_digest(arch, "1");
            check(d1.rfind("error", 0) != 0 && !d1.empty(), key + ": level 1 makes code");
            if (arch == 2) check(first_line(d1) != head, key + ": level 1 changes the ARM code (the switch does something)");
            check(dbg::jit_emit_digest(arch, "1") == d1, key + ": level 1 is the same code every time");
            const std::string d2 = dbg::jit_emit_digest(arch, "2");
            check(d2.rfind("error", 0) != 0 && !d2.empty(), key + ": level 2 makes code");
            if (arch == 2) check(first_line(d2) != first_line(d1), key + ": level 2 changes the ARM code beyond level 1");
            check(dbg::jit_emit_digest(arch, "2") == d2, key + ": level 2 is the same code every time");
            check(dbg::jit_emit_digest(arch, "bogus").rfind("error:", 0) == 0, key + ": a bad spec is an error, not code");
        }
    }
    check(loaded >= 20, "at least 20 bundled carts loaded (" + std::to_string(loaded) + ")");
    if (!update) {
        if (changed || unrecorded)
            std::printf("note: %d carts (per emitter) changed and %d have no record since the golden file was written: record again with --update\n", changed, unrecorded);
        check(verified >= 30, "level 0 was compared with the record for at least 30 cart and emitter pairs (" + std::to_string(verified) + ")");
    }
    if (update && loaded != n) std::printf("jit_level_test: %d of %d carts do not load: the record is not written\n", n - loaded, n);
    else if (update) {
        std::ofstream o(golden_path, std::ios::trunc);
        o << recorded;
        std::printf("jit_level_test: wrote %s\n", golden_path.c_str());
    }

    // ---- a host with a JIT: the level of the loaded module ----
    ec_set_backend(0);
    ec_set_codegen_level(0);
    if (load_cart(0) == 0 && ec_stat(16) != 0) {
        check(ec_stat(19) == 0, "ec_stat(19) is 0 at level 0");
        ec_set_codegen_level(1);
        check(load_cart(0) == 0 && ec_stat(16) != 0 && ec_stat(19) == 1, "level 1: the next load reports level 1");
        ec_set_codegen_level(2);
        check(load_cart(0) == 0 && ec_stat(16) != 0 && ec_stat(19) == 2, "level 2: the next load reports level 2");
        check(ec_set_codegen_spec("cmpbr,layout") == 0 && load_cart(0) == 0 && ec_stat(16) != 0 && ec_stat(19) == 3,
              "a list of words reports level 3");
        ec_set_codegen_level(0);
        check(load_cart(0) == 0 && ec_stat(19) == 0, "back to level 0");
        ec_set_backend(1);
        check(load_cart(0) == 0 && ec_stat(16) == 0 && ec_stat(19) == 0, "on the interpreter ec_stat(19) is 0");
    } else {
        std::printf("note: no JIT on this host, the level of a loaded module was not checked\n");
    }

    std::printf("jit_level_test: %d checks passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
