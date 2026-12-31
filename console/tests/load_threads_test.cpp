// load_threads_test.cpp - loading a cart on several threads gives what loading it on one gives (console/core/load_workers.hpp).
//
//   * Every bundled cart, on 1, 2, 3 and 8 threads: the same messages, the same lowered program (a digest of its printed form), the same machine
//     code of both emitters at levels 0 and 2 (debug::jit_emit_digest, which emits through the same call as the JIT), the same numbers for a
//     tick run on the JIT (units, picture, audio records).
//   * What goes wrong goes wrong in the same words: functions that cannot be lowered (all of them, in the program's order), a cart over the
//     instruction limit (the function at which it is passed).
//   * An indirect call whose layout no function has: its number in the code does not depend on the order of emission. The control: a table that
//     is not frozen gives numbers by order.
//   * Functions the emitter refuses (IR made by hand: no text of a cart gets that far): the first one in slot order and its words, whatever
//     thread met which refusal first; the code of the others is the same for every number of threads.
//   * try and catch in functions that lie anywhere in the code of the cart (among others, behind others): the same values on the
//     interpreter and on this machine's JIT, at both levels. (The AArch64 entry of a catch is an address made of its page: a function
//     with one must start on a 4 KiB boundary of the cart's one mapping.)
//   * for_each_on itself: every index once, an exception comes back as false and nothing is left running; its `own` job runs on the calling thread.
//   * A shader with a long expression, where a helper's stack is a fraction of the loading thread's (every helper on macOS; here the test starts
//     itself again with a small stack limit, which is what a new thread gets, and raises the limit of its own stack): the shaders
//     are written on the loading thread, whose stack the load is sized for.
#include "call_layout.hpp"
#include "console_jit.hpp"
#include "ember_console.hpp"
#include "load_workers.hpp"
#include "thin_ir.hpp"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
#if defined(__linux__)
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace dbg = ember::console::debug;

// A build with a sanitizer needs several times the stack: the start with small helper stacks says nothing there.
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define LOAD_THREADS_SANITIZED 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) || __has_feature(memory_sanitizer)
#define LOAD_THREADS_SANITIZED 1
#endif
#endif

static int g_fail = 0, g_pass = 0;
static void check(bool c, const std::string& m) {
    if (c) { ++g_pass; return; }
    ++g_fail;
    std::fprintf(stderr, "FAIL: %s\n", m.c_str());
}
static std::string first_line(const std::string& s) { return s.substr(0, s.find('\n')); }
static std::string diag() { return std::string(ec_diag_ptr(), size_t(ec_diag_len())); }
static int load(const std::string& src) {
    char* buf = ec_src_buffer(int(src.size()));
    if (!buf) return -99;
    std::memcpy(buf, src.data(), src.size());
    return ec_load(int(src.size()), 1);
}

struct Seen {
    int rc = 0;
    std::string diag, ir, x0, x2, a0, a2, run;
    bool operator==(const Seen& o) const {
        return rc == o.rc && diag == o.diag && ir == o.ir && x0 == o.x0 && x2 == o.x2 && a0 == o.a0 && a2 == o.a2 && run == o.run;
    }
};
static std::string differs(const Seen& a, const Seen& b) {
    if (a.rc != b.rc) return "result";
    if (a.diag != b.diag) return "messages: " + first_line(a.diag) + " | " + first_line(b.diag);
    if (a.ir != b.ir) return "lowered program";
    if (a.x0 != b.x0) return "x64 level 0";
    if (a.x2 != b.x2) return "x64 level 2";
    if (a.a0 != b.a0) return "arm64 level 0";
    if (a.a2 != b.a2) return "arm64 level 2";
    if (a.run != b.run) return "run: " + a.run + " | " + b.run;
    return "";
}

static Seen look(const std::string& src, int threads, int ticks) {
    dbg::set_load_threads(threads);
    ec_set_backend(0);
    ec_set_codegen_level(2);
    ec_set_seed(7);
    Seen s;
    s.rc = load(src);
    s.diag = diag();
    if (s.rc < 0) return s;
    s.ir = dbg::lowered_digest();
    s.x0 = dbg::jit_emit_digest(1, "0");
    s.x2 = dbg::jit_emit_digest(1, "2");
    s.a0 = dbg::jit_emit_digest(2, "0");
    s.a2 = dbg::jit_emit_digest(2, "2");
    int64_t units = 0, audio = 0;
    int rc = 0;
    for (int t = 0; t < ticks && rc == 0; ++t) { rc = ec_tick(0); units += ec_stat(0); audio += ec_audio_count(); }
    uint64_t h = 14695981039346656037ULL;
    const uint8_t* fb = reinterpret_cast<const uint8_t*>(ec_framebuffer());
    for (int i = 0; i < ec_width() * ec_height(); ++i) { h ^= fb[i]; h *= 1099511628211ULL; }
    s.run = "rc " + std::to_string(rc) + " units " + std::to_string(units) + " audio " + std::to_string(audio) + " picture " + std::to_string(h) +
            " backend " + std::to_string(ec_stat(16)) + " level " + std::to_string(ec_stat(19));
    return s;
}

// A cart whose shader (and a function the shader calls) is one sum of `terms` terms.
static std::string deep_shader_cart(int terms) {
    std::string sum = "v";
    for (int k = 0; k < terms; ++k) sum += " + v";
    std::string src;
    for (int k = 0; k < 12; ++k) src += "fn ok" + std::to_string(k) + "(x: i64) -> i64 {\n  return x * " + std::to_string(k) + " + 1;\n}\n";
    src += "fn long_sum(v: i64) -> i64 {\n  return " + sum + ";\n}\n";
    src += "@shader\nfn far(x: f32, y: f32) -> i64 {\n  let v: i64 = x as i64;\n  return lit(1 + (" + sum + " + long_sum(v)) % 7, 70);\n}\n";
    src += "@on_tick\nfn tick() {\n  shade(far);\n}\n";
    return src;
}
// The same on one thread and on several; 0 when it is. (450 terms: little for the stack of a loading thread. Which thread takes which piece
// of work is not defined, so every number of threads loads it `rounds` times.)
static int deep_shader_same(int rounds) {
#if defined(LOAD_THREADS_SANITIZED)
    const std::string src = deep_shader_cart(12);   // (a sanitizer's frames are many times larger: more is refused as too deep there)
#else
    const std::string src = deep_shader_cart(450);
#endif
    const Seen one = look(src, 1, 2);
    check(one.rc >= 0, "the cart with a long shader expression loads: " + first_line(one.diag));
    for (int r = 0; r < rounds; ++r)
        for (int t : {2, 3, 8}) { const Seen many = look(src, t, 2); check(one == many, "a long shader expression on " + std::to_string(t) + " threads differs in " + differs(one, many)); }
    return g_fail ? 1 : 0;
}

int main(int argc, char** argv) {
    using ember::console::for_each_on;
    const int kThreads[] = {2, 3, 8};
#if defined(__linux__)
    if (argc > 1 && std::strcmp(argv[1], "--small-helper-stacks") == 0) {
        // Started again by the test below with a stack limit of 256 KB: that is what a new thread gets from here on. This thread's own stack
        // may grow to the limit of the moment, so it gets its megabytes back.
        rlimit rl{};
        if (getrlimit(RLIMIT_STACK, &rl) != 0) return 77;
        const rlim_t want = rlim_t(8) << 20;
        rl.rlim_cur = rl.rlim_max == RLIM_INFINITY || rl.rlim_max > want ? want : rl.rlim_max;
        if (rl.rlim_cur < (rlim_t(4) << 20) || setrlimit(RLIMIT_STACK, &rl) != 0) return 77;   // no room to give back: nothing to show
        return deep_shader_same(4) == 0 ? 0 : 3;
    }
#else
    (void)argc; (void)argv;
#endif

    // ---- the number of threads from the environment is read when the program starts ----
    // (A host may load on a thread of its own while its main thread changes the environment: nothing of a load may read it.)
#if !defined(_WIN32)
    {
        const char* env = std::getenv("EMBER_LOAD_THREADS");
        const bool given = env != nullptr;
        const std::string at_start = given ? env : "";
        const bool seven = given && std::atoi(at_start.c_str()) == 7;
        setenv("EMBER_LOAD_THREADS", seven ? "6" : "7", 1);   // before anything asked for the number
        const int used = dbg::load_threads_used();
        check(used != (seven ? 6 : 7), "EMBER_LOAD_THREADS set after the start changes nothing (" + std::to_string(used) + " threads)");
        check(used >= 1 && used <= ember::console::kMaxLoadThreads && (given || used <= 4), "the number of threads is 1 to 4 when nothing asks for more: " + std::to_string(used));
        if (given) setenv("EMBER_LOAD_THREADS", at_start.c_str(), 1); else unsetenv("EMBER_LOAD_THREADS");
    }
#endif

    // ---- the helper ----
    for (int t : {0, 1, 2, 3, 8, 99}) {
        std::vector<std::atomic<int>> hit(1000);
        check(for_each_on(t, hit.size(), [&](size_t i) { hit[i].fetch_add(1); }), "for_each_on succeeds");
        bool once = true;
        for (auto& h : hit) once = once && h.load() == 1;
        check(once, "every index once on " + std::to_string(t) + " threads");
        check(for_each_on(t, 0, [&](size_t) { throw std::runtime_error("never"); }), "nothing to do is no failure");
        check(!for_each_on(t, 100, [&](size_t i) { if (i == 40) throw std::runtime_error("x"); }), "an exception comes back as false");
    }

    {   // the `own` job: on the calling thread, once, also when there is nothing else to do; an exception out of it is a failure
        const std::thread::id me = std::this_thread::get_id();
        for (int t : {1, 3, 8})
            for (size_t n : {size_t(0), size_t(1), size_t(200)}) {
                std::atomic<int> runs{0}, done{0};
                bool here = false;
                const bool ok = for_each_on(t, n, [&](size_t) { done.fetch_add(1); }, [&] { runs.fetch_add(1); here = std::this_thread::get_id() == me; });
                check(ok && runs.load() == 1 && here && size_t(done.load()) == n, "the own job runs once on the calling thread (" + std::to_string(t) + " threads, " + std::to_string(n) + " indexes)");
            }
        check(!for_each_on(3, 50, [&](size_t) {}, [] { throw std::runtime_error("own"); }), "an exception out of the own job comes back as false");
    }

    // ---- a shader that goes deep, with helpers whose stack is small ----
    deep_shader_same(2);   // (on macOS every helper has 512 KB)
#if defined(__linux__) && defined(LOAD_THREADS_SANITIZED)
    std::printf("load_threads_test: a sanitizer build: the start with small helper stacks is skipped\n");
#elif defined(__linux__)
    {
        rlimit rl{};
        const bool have = getrlimit(RLIMIT_STACK, &rl) == 0;
        const rlim_t small = rlim_t(256) << 10;
        if (have && (rl.rlim_max == RLIM_INFINITY || rl.rlim_max >= (rlim_t(4) << 20))) {
            std::fflush(nullptr);
            const pid_t kid = fork();
            if (kid == 0) {
                rlimit low = rl;
                low.rlim_cur = small;
                if (setrlimit(RLIMIT_STACK, &low) != 0) _exit(77);
                execl("/proc/self/exe", argv[0], "--small-helper-stacks", static_cast<char*>(nullptr));
                _exit(77);
            }
            int st = 0;
            const bool waited = kid > 0 && waitpid(kid, &st, 0) == kid;
            // 0: the same on every number of threads. 3: not the same. A signal: a helper ran out of stack. Any other end is a place where
            // the test cannot start itself again (77, or an emulator that takes the program's place and stops with its own code).
            const bool done = waited && WIFEXITED(st) && WEXITSTATUS(st) == 0;
            const bool bad = !waited || WIFSIGNALED(st) || (WIFEXITED(st) && WEXITSTATUS(st) == 3);
            if (!done && !bad) std::printf("load_threads_test: the small-stack start could not be set up here (ended with %d): skipped\n", WEXITSTATUS(st));
            else check(done, "a long shader expression loads when the helpers have 256 KB of stack" +
                                 std::string(waited && WIFSIGNALED(st) ? " (died of signal " + std::to_string(WTERMSIG(st)) + ")" : ""));
        } else {
            std::printf("load_threads_test: the stack limit cannot be raised again here: the small-stack start is skipped\n");
        }
    }
#endif

    // ---- every bundled cart ----
    int carts = 0;
    for (int i = 0; i < ec_cart_count(); ++i) {
        const std::string name(ec_cart_name_ptr(i), size_t(ec_cart_name_len(i)));
        const std::string src(ec_cart_src_ptr(i), size_t(ec_cart_src_len(i)));
        const Seen one = look(src, 1, 20);
        check(one.rc >= 0, name + " loads: " + first_line(one.diag));
        check(one.x0 != one.x2 || one.a0 != one.a2, name + ": the digest tells two levels apart (control)");
        check(!one.ir.empty() && one.x0.rfind("error", 0) != 0 && one.a2.rfind("error", 0) != 0, name + ": there is a program and code to compare");
        for (int t : kThreads) {
            const Seen many = look(src, t, 20);
            check(one == many, name + " on " + std::to_string(t) + " threads differs in " + differs(one, many));
        }
        ++carts;
    }
    check(carts >= 20, "at least 20 bundled carts");

    // ---- refusals: the same words in the same order ----
    {
        std::string bad;
        for (int k = 0; k < 40; ++k) {
            const std::string n = std::to_string(k);
            if (k % 7 == 3) bad += "@obf(\"mba\") fn big" + n + "(x: i64) -> i64 {\n  return x + " + n + ";\n}\n";   // the lowering has no form for it
            else bad += "fn ok" + n + "(x: i64) -> i64 {\n  return x * " + n + ";\n}\n";
        }
        bad += "@on_tick fn tick() { }\n";
        const Seen one = look(bad, 1, 0);
        check(one.rc < 0, "a cart with functions that cannot be lowered is refused: " + first_line(one.diag) + "");
        int lines = 0;
        for (size_t p = 0; (p = one.diag.find("lower\t", p)) != std::string::npos; ++p) ++lines;
        check(lines == 6, "one message per function that cannot be lowered (" + std::to_string(lines) + ")");
        for (int t : kThreads) { const Seen many = look(bad, t, 0); check(one == many, "refusals on " + std::to_string(t) + " threads differ in " + differs(one, many)); }
    }
    {
        std::string huge = "global g: i64 = 0;\n";   // over the cart's limit of 524,288 IR instructions, in little text
        std::string body;
        for (int k = 0; k < 900; ++k) body += "g=g*3+x;";
        for (int f = 0; f < 130; ++f) huge += "fn fun" + std::to_string(f) + "(x: i64) {\n" + body + "\n}\n";
        huge += "@on_tick fn tick() { }\n";
        const Seen one = look(huge, 1, 0);
        check(one.rc < 0 && one.diag.find("IR instructions in all") != std::string::npos, "a cart over the instruction limit is refused: " + first_line(one.diag));
        for (int t : kThreads) { const Seen many = look(huge, t, 0); check(one == many, "the limit on " + std::to_string(t) + " threads differs in " + differs(one, many)); }
    }

    // ---- layout numbers ----
    {
        std::string ind;   // handles of layouts that only some call sites have
        for (int k = 0; k < 30; ++k) {
            const std::string n = std::to_string(k);
            std::string ps, as;
            for (int a = 0; a < k % 6; ++a) { ps += std::string(a ? ", " : "") + ((k + a) % 3 ? "i64" : "f64"); as += std::string(a ? ", " : "") + ((k + a) % 3 ? "1" : "1.0"); }
            ind += "fn call" + n + "(h: fn(" + ps + ") -> i64, go: bool) -> i64 {\n  if (go) { return h(" + as + "); }\n  return 0;\n}\n";
        }
        ind += "@on_tick fn tick() { }\n";
        const Seen one = look(ind, 1, 3);
        check(one.rc >= 0, "the cart of indirect calls loads: " + first_line(one.diag));
        for (int t : kThreads)
            for (int k = 0; k < 5; ++k) { const Seen many = look(ind, t, 3); check(one == many, "indirect calls on " + std::to_string(t) + " threads differ in " + differs(one, many)); }

        ember::FnLayoutTable loose(4), frozen(4);
        for (auto* tb : {&loose, &frozen}) { tb->set_slot(0, tb->intern("a")); tb->set_slot(1, tb->intern("b")); }
        frozen.freeze();
        check(loose.intern("x") != loose.intern("y"), "a table that is not frozen numbers unknown layouts by order (control)");
        check(frozen.intern("x") == frozen.intern("y"), "a frozen table has one number for every layout no function has");
        check(frozen.intern("x") != frozen.slot(0) && frozen.intern("x") != frozen.slot(1) && frozen.intern("x") != 0, "and no slot holds it");
        check(frozen.intern("a") == frozen.slot(0) && frozen.intern("b") == frozen.slot(1), "a layout that a function has keeps its number");
    }

    // ---- refusals of the emitter ----
#if defined(EMBER_CONSOLE_HAS_JIT)
    {
        using namespace ember;
        // kind 0: `return 7 * (k + 1)`. kind 1: returns a value nothing made (the emitter throws). kind 2: a block without an end (the check
        // before the emitter refuses it).
        auto make = [](int k, int kind) {
            ThinFunction f;
            f.name = "fn" + std::to_string(k);
            f.slot = k;
            f.ret_type = &type_i64();
            f.frame.frame_size = 32;
            f.frame.next_local_off = 8;
            ThinBlock b;
            b.id = 0;
            if (kind == 0) {
                for (int r = 0; r <= k % 5; ++r) {   // (of different lengths: the largest are emitted first)
                    ThinInstr c;
                    c.op = ThinOp::ConstInt; c.dst = 1; c.meta.frame_off = -16; c.meta.type = &type_i64(); c.meta.width = 8; c.imm.i = 7 * (k + 1);
                    b.instrs.push_back(c);
                }
                b.term.kind = TermKind::Return; b.term.ret = 1;
            } else if (kind == 1) {
                b.term.kind = TermKind::Return; b.term.ret = 9;
            }
            f.blocks.push_back(b);
            return f;
        };
        auto bytes_of = [](const std::vector<CompiledFn>& v, size_t upto) {
            std::string all;
            for (size_t k = 0; k < upto && k < v.size(); ++k) { all += v[k].name + ":"; all.append(reinterpret_cast<const char*>(v[k].bytes.data()), v[k].bytes.size()); }
            return all;
        };
        for (int round = 0; round < 3; ++round) {
            // round 0: nothing is refused. 1: the emitter refuses 11 and 29, the check refuses 17 and 33. 2: the check's refusal comes first.
            std::vector<ThinFunction> fns;
            for (int k = 0; k < 40; ++k) {
                int kind = 0;
                if (round == 1) kind = k == 11 || k == 29 ? 1 : k == 17 || k == 33 ? 2 : 0;
                if (round == 2) kind = k == 9 || k == 30 ? 2 : k == 21 ? 1 : 0;
                fns.push_back(make(k, kind));
            }
            InterpDispatch dispatch;
            std::vector<size_t> slots;
            for (size_t k = 0; k < fns.size(); ++k) { dispatch.push_back(&fns[k]); slots.push_back(k); }
            const size_t want = round == 0 ? fns.size() : round == 1 ? 11 : 9;
            for (int arch : {1, 2}) {
                const CodeGenCtx ctx;
                const std::string tag = " (round " + std::to_string(round) + ", arch " + std::to_string(arch) + ")";
                std::vector<CompiledFn> one;
                std::string why1;
                const size_t at1 = ember::console::emit_functions(dispatch, slots, ctx, arch, 1, one, why1);
                check(at1 == want, "one thread stops at the first function that is refused: " + std::to_string(at1) + " " + why1 + tag);
                if (round == 0) check(why1.empty() && !one.empty() && !one[0].bytes.empty() && one[0].bytes != one[39].bytes, "the functions made by hand are emitted (control)" + tag);
                else check(why1.find("fn" + std::to_string(want)) != std::string::npos, "the words name it: " + why1 + tag);
                for (int t : kThreads)
                    for (int rep = 0; rep < 6; ++rep) {
                        std::vector<CompiledFn> many;
                        std::string why;
                        const size_t at = ember::console::emit_functions(dispatch, slots, ctx, arch, t, many, why);
                        check(at == at1 && why == why1, "a refusal by the emitter on " + std::to_string(t) + " threads: " + std::to_string(at) + " " + why + tag);
                        check(bytes_of(many, at1) == bytes_of(one, at1), "the code before it is the same on " + std::to_string(t) + " threads" + tag);
                    }
            }
        }
    }
#endif

    // ---- try and catch anywhere in the code of the cart ----
    {
        std::string src = "global r0: i64 = 0; global r1: i64 = 0; global r2: i64 = 0; global r3: i64 = 0; global t: i64 = 0;\n";
        auto pads = [&](int from, int to) {   // plain functions of different lengths between the ones that catch
            for (int k = from; k < to; ++k) {
                src += "fn pad" + std::to_string(k) + "(x: i64) -> i64 {\n  let mut v: i64 = x;\n";
                for (int j = 0; j <= k % 7; ++j) src += "  v = v * " + std::to_string(3 + j) + " + " + std::to_string(k) + ";\n";
                src += "  return v;\n}\n";
            }
        };
        pads(0, 9);
        src += "fn thrower(x: i64) -> i64 {\n  if (x > 2) { throw x * 10; }\n  return x;\n}\n";
        pads(9, 14);
        src += "fn guarded(x: i64) -> i64 {\n  let mut s: i64 = 0;\n  try { s = thrower(x) + 1; } catch (e) { s = e + 5; }\n  return s;\n}\n";
        pads(14, 31);
        src += "fn nested(x: i64) -> i64 {\n  let mut s: i64 = 0;\n"
               "  try {\n    try { s = thrower(x); } catch (e) { s = e; throw s + 1; }\n  } catch (f) { s = s + f * 100; }\n  return s;\n}\n";
        pads(31, 34);
        src += "fn in_loop(n: i64) -> i64 {\n  let mut s: i64 = 0;\n  let mut i: i64 = 0;\n"
               "  while (i < n) {\n    try { s = s + thrower(i); } catch (e) { s = s + e + pad3(i); }\n    i += 1;\n  }\n  return s;\n}\n";
        pads(34, 60);
        src += "@on_tick\nfn tick() {\n  t += 1;\n  r0 = r0 + guarded(t) + guarded(t + 2);\n  r1 = r1 + nested(t + 1);\n  r2 = r2 + in_loop(6);\n"
               "  let mut k: i64 = 2;\n  let th = fn[&k](x: i64) -> i64 { k = 1000; if (x == 5) { throw 7; } return x; };\n"
               "  try { r3 = pad0(th(5)); } catch (e) { r3 = r3 + k + e; }\n}\n";
        auto values = [&](int backend, int level, int threads) {
            dbg::set_load_threads(threads);
            ec_set_backend(backend);
            ec_set_codegen_level(level);
            ec_set_seed(7);
            std::string out;
            const int rc = load(src);
            if (rc < 0) return "does not load: " + first_line(diag());
            for (int k = 0; k < 4; ++k) out += "tick " + std::to_string(ec_tick(0)) + " ";
            for (const char* g : {"r0", "r1", "r2", "r3", "t"}) {
                int64_t v = -1;
                out += std::string(g) + "=" + (dbg::read_global_i64(g, &v) ? std::to_string(v) : std::string("?")) + " ";
            }
            return out + (backend == 1 ? "" : "backend " + std::to_string(ec_stat(16)));
        };
        const std::string want = values(1, 0, 1);
        check(want == "tick 0 tick 0 tick 0 tick 0 r0=285 r1=12422 r2=23424 r3=4028 t=4 ", "(control) the interpreter's values of the cart that catches: " + want);
        const int native = ember::console::jit_backend_id();
        for (int level : {0, 2})
            for (int t : {1, 3}) {
                const std::string got = values(0, level, t);
                check(got == want + "backend " + std::to_string(native),
                      "try and catch anywhere in the code, level " + std::to_string(level) + ", " + std::to_string(t) + " threads: " + got + " (the interpreter: " + want + ")");
            }
        ec_set_backend(0);
        ec_set_codegen_level(2);
        dbg::set_load_threads(0);
    }

    std::printf("load_threads_test: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
