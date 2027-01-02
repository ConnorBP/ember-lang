// pocket_jit_guard_test - the JIT quarantine marker (console/native/pocket_jit_guard.hpp, docs/planning/plan_CONSOLE_JIT.md 4.7):
// the marker lifecycle, the crash record written by a real fatal signal in a forked child, strikes, build expiry, the SIGTERM
// path and --jit-retry. SDL-free; runs under QEMU too. Unix only (fork, signals).
#include "pocket_backend.hpp"
#include "pocket_host.hpp"
#include "pocket_jit_guard.hpp"
#include "../../tools/test_tmp/tidy.h"

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include <fcntl.h>
#include <ctime>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

using namespace ember::pocket;

static int g_fail = 0, g_checks = 0;
static void check(bool ok, const std::string& what) {
    ++g_checks;
    if (!ok) { ++g_fail; std::printf("FAIL %s\n", what.c_str()); std::fflush(stdout); }
}

// One saves dir per case. Files are removed one by one (no recursive delete); only the names the guard can create.
struct Saves {
    std::string dir;
    Saves() {
        dir = tidy::mk("pocket_jit_guard_test");
    }
    std::string path(const char* name) const { return dir + "/" + name; }
    bool has(const char* name) const { struct stat st; return ::stat(path(name).c_str(), &st) == 0; }
    std::string read(const char* name) const {
        std::ifstream f(path(name), std::ios::binary);
        std::string s((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
        return s;
    }
    void write(const char* name, const std::string& text) const {
        std::ofstream f(path(name), std::ios::binary | std::ios::trunc);
        f << text;
    }
    ~Saves() {
        for (const char* n : {"jit.booting", "jit.crashed", "jit_quarantine.txt", "jit_quarantine.txt.tmp"}) std::remove(path(n).c_str());
        ::rmdir(dir.c_str());
    }
};

// Runs `fn` in a forked child; returns the raw wait status.
template <class F> static int in_child(F fn) {
    std::fflush(stdout);
    const pid_t pid = fork();
    if (pid == 0) {
        fn();
        std::_Exit(0);
    }
    int st = 0;
    waitpid(pid, &st, 0);
    return st;
}

// Unbounded recursion that cannot be turned into a loop: a stack overflow with a fat frame.
static volatile char* g_sink;
__attribute__((noinline)) static int recurse(int n) {
    volatile char pad[4096];
    pad[0] = char(n);
    g_sink = pad;
    return recurse(n + 1) + pad[0];
}

int main() {
    const std::string K1 = jit_key("cart", "source one"), K2 = jit_key("cart", "source two"), K3 = jit_key("other", "source one");
    {   // the last text's hash is remembered: never for another text, also not for one of the same length at the same address
        std::string t = "source one";
        const std::string h1 = cart_text_sha256(t);
        t[7] = 't'; t[8] = 'w'; t[9] = 'o';
        const std::string h2 = cart_text_sha256(t);
        check(h1 + " cart" == K1 && h2 + " cart" == K2 && h1 != h2, "a changed text gets its own hash");
        check(cart_text_sha256("source one") == h1 && cart_text_sha256("source one") == h1 && cart_text_sha256("").size() == 64, "and the old one its old hash again");
    }
    check(K1 != K2 && K1 != K3, "a changed source or id is a different key");
    check(K1.size() > 64 && K1.find(" cart") == 64, "the key is sha256 hex + ' ' + id");

    // ---- the marker lifecycle: arm writes it, disarm removes it, tick_clean counts 300 ----
    {
        Saves s;
        ::setenv("EMBER_POCKET_JIT_CLEAN_TICKS", "5", 1);
        JitGuard g;
        g.init(s.dir);
        g.arm(K1);
        check(g.armed() && s.has("jit.booting") && s.read("jit.booting").substr(0, K1.size()) == K1 && s.read("jit.booting").find("\n" + std::to_string(long(::getpid())) + " ") == K1.size(), "arm writes jit.booting with the key and the pid");
        g.disarm();
        check(!g.armed() && !s.has("jit.booting"), "disarm removes the marker");
        g.arm(K1);
        for (int i = 0; i < 4; ++i) g.tick_clean();
        check(g.armed() && s.has("jit.booting"), "threshold - 1 clean ticks keep the marker");
        g.tick_clean();
        check(!g.armed() && !s.has("jit.booting"), "the threshold tick removes the marker");
        g.tick_clean();
        check(!g.armed(), "tick_clean while disarmed is a no-op");
        ::unsetenv("EMBER_POCKET_JIT_CLEAN_TICKS");
    }
    {   // the default threshold is 300
        Saves s;
        JitGuard g;
        g.init(s.dir);
        g.arm(K1);
        for (int i = 0; i < 299; ++i) g.tick_clean();
        check(g.armed(), "299 clean ticks keep the marker (default threshold 300)");
        g.tick_clean();
        check(!g.armed(), "300 clean ticks clear it");
    }
    {   // the saves dir is created when missing
        Saves s;
        const std::string sub = s.dir + "/fresh/saves";
        JitGuard g;
        g.init(sub);
        g.arm(K1);
        check(g.armed() && ::access((sub + "/jit.booting").c_str(), F_OK) == 0, "init creates a missing saves dir so a fresh install is protected");
        g.disarm();
        std::remove((sub + "/jit_quarantine.txt").c_str());
        ::rmdir(sub.c_str());
        ::rmdir((s.dir + "/fresh").c_str());
    }

    // ---- a game with a very long name is guarded like any other: its crash is recorded and counted ----
    {
        Saves s;
        const std::string KL = jit_key(std::string(300, 'n'), "source one");
        check(KL.size() < 256 && KL != jit_key("n", "source one") && KL != jit_key(std::string(300, 'n'), "source two"), "a long name gives a key that fits and is still the game's own");
        const int st = in_child([&] {
            JitGuard g;
            g.init(s.dir);
            install_crash_handler();
            g.arm(KL);
            std::raise(SIGSEGV);
        });
        check(WIFSIGNALED(st) && s.has("jit.crashed") && s.read("jit.crashed") == KL, "long name: the crash is recorded under the key");
        JitGuard g;
        g.init(s.dir);
        check(g.strikes(KL) == 1, "long name: the next start counts one strike");
    }

    // ---- a real SIGSEGV in a child: the record is written, the process still dies of the signal ----
    {
        Saves s;
        const int st = in_child([&] {
            JitGuard g;
            g.init(s.dir);
            install_crash_handler();
            g.arm(K1);
            std::raise(SIGSEGV);
        });
        check(WIFSIGNALED(st) && WTERMSIG(st) == SIGSEGV, "the child dies of SIGSEGV (the handler re-raises with the default action)");
        check(s.has("jit.crashed") && s.read("jit.crashed") == K1, "jit.crashed holds the key");
        check(s.has("jit.booting"), "jit.booting is still there after the crash");
        {   // next start: one strike, one interpreter load, then the JIT again
            JitGuard g;
            g.init(s.dir);
            check(g.strikes(K1) == 1, "the next start counts one strike");
            check(!s.has("jit.booting") && !s.has("jit.crashed"), "init clears the marker and the record");
            std::string why;
            check(g.quarantined(K1, &why) && why == "crash with the JIT last time; retrying the JIT next time", "one interpreter load: '" + why + "'");
            check(!g.quarantined(K1, &why), "then the JIT again (the once is consumed)");
            check(!g.quarantined(K2, &why), "another source (K2) is not quarantined");
            check(!g.quarantined(K3, &why), "another id (K3) is not quarantined");
            // crash again: strike 2
            const int st2 = in_child([&] {
                JitGuard c;
                c.init(s.dir);
                install_crash_handler();
                c.arm(K1);
                std::raise(SIGSEGV);
            });
            check(WIFSIGNALED(st2) && WTERMSIG(st2) == SIGSEGV, "the second crash also dies of SIGSEGV");
        }
        JitGuard g;
        g.init(s.dir);
        check(g.strikes(K1) == 2, "two crashes: two strikes");
        std::string why;
        check(g.quarantined(K1, &why) && why.compare(0, 25, "quarantined after 2 crash") == 0, "two strikes: persistent quarantine ('" + why + "')");
        check(g.quarantined(K1, &why) && g.quarantined(K1, &why), "the persistent reason applies on every call");
        check(!g.quarantined(K2, &why) && !g.quarantined(K3, &why), "isolation: K2 and K3 are not quarantined");
        // --jit-retry: choose_backend ignores the quarantine
        CartSource c;
        c.id = "cart";
        c.src = "source one";
        c.script_path = "x";
        BackendPolicy p;
        p.guard = &g;
        BackendChoice ch = choose_backend(c, p);
        check(!ch.jit && ch.reason.compare(0, 11, "quarantined") == 0, "choose_backend: a 2-strike cart runs on the interpreter");
        p.jit_retry = true;
        check(choose_backend(c, p).jit, "--jit-retry ignores a 2-strike entry");
        // build identity: another build's list expires
        s.write("jit_quarantine.txt", "exe some-other-build\n" + K1 + " 2\n");
        JitGuard g2;
        g2.init(s.dir);
        check(g2.strikes(K1) == 0, "a list written by another build is dropped on init");
        // and the same identity keeps it
        s.write("jit_quarantine.txt", "exe " + exe_identity() + "\n" + K1 + " 2\n");
        JitGuard g3;
        g3.init(s.dir);
        check(g3.strikes(K1) == 2, "a list written by this build is kept");
        // the identity survives a copy (the launcher's RAM copy per launch) and a touch, and changes with the bytes
        {
            const std::string me = exe_identity();
#if defined(__linux__)
            check(!me.empty() && me != "unknown", "the running executable has a real identity");
            const std::string cp = s.path("exe_copy");
            {
                std::ifstream in("/proc/self/exe", std::ios::binary);
                std::ofstream out(cp, std::ios::binary | std::ios::trunc);
                out << in.rdbuf();
            }
            check(file_identity(cp) == me, "a copy of the executable has the same identity");
            struct timespec ts[2] = {{1000000000, 0}, {1000000000, 0}};
            ::utimensat(AT_FDCWD, cp.c_str(), ts, 0);
            check(file_identity(cp) == me, "a touched copy (new mtime) has the same identity");
            {
                std::ofstream out(cp, std::ios::binary | std::ios::app);
                out << 'x';
            }
            check(file_identity(cp) != me, "a changed executable has another identity");
            std::remove(cp.c_str());
            check(file_identity(cp) == "unknown", "a missing file is unknown");
#endif
            // a list written under this identity keeps its strikes through a launch from another copy
            s.write("jit_quarantine.txt", "exe " + me + "\n" + K1 + " 1\n");
            JitGuard gc;
            gc.init(s.dir);
            check(gc.strikes(K1) == 1, "a strike survives a restart of the same build");
        }
        // a clean session resets the count
        ::setenv("EMBER_POCKET_JIT_CLEAN_TICKS", "3", 1);
        JitGuard g4;
        g4.init(s.dir);
        g4.arm(K1);
        for (int i = 0; i < 3; ++i) g4.tick_clean();
        JitGuard g5;
        g5.init(s.dir);
        check(g5.strikes(K1) == 0, "clean ticks reset the key's strikes (persisted)");
        ::unsetenv("EMBER_POCKET_JIT_CLEAN_TICKS");
    }

    // ---- a marker whose process is still running is not a crash (a second instance on the same saves dir) ----
    {
        Saves s;
        int up[2], down[2];
        check(::pipe(up) == 0 && ::pipe(down) == 0, "pipes");
        const pid_t kid = fork();
        if (kid == 0) {
            JitGuard g;
            g.init(s.dir);
            g.arm(K1);
            char c = 'r';
            if (::write(up[1], &c, 1) != 1) std::_Exit(3);
            if (::read(down[0], &c, 1) < 0) std::_Exit(4);
            std::_Exit(0);   // no disarm: this is the "still running" marker; SIGKILL below stands in for the crash
        }
        char c = 0;
        check(::read(up[0], &c, 1) == 1, "the first instance armed");
        {
            JitGuard g2;
            g2.init(s.dir);
            std::string why;
            check(s.has("jit.booting"), "a running owner's marker is not deleted by a second instance");
            check(!g2.quarantined(K1, &why) && g2.interp_once_key().empty(), "a running owner's marker costs no interpreter load");
            check(!g2.last_run_broke(), "nor does it say that the last run broke");
        }
        ::kill(kid, SIGKILL);
        int st = 0;
        waitpid(kid, &st, 0);
        {
            JitGuard g3;
            g3.init(s.dir);
            std::string why;
            check(g3.last_run_broke(), "a dead owner's marker says that the last run broke");
            check(g3.quarantined(K1, &why) && !s.has("jit.booting"), "control: once the owner is dead the same marker is stale (one interpreter load, removed)");
        }
        // a marker with a pid that is not running (or an old marker with no pid line) is stale too
        s.write("jit.booting", K1 + "\n2147483646 0\n");
        JitGuard g4;
        g4.init(s.dir);
        std::string why;
        check(g4.quarantined(K1, &why), "a marker naming a dead pid is stale");
        ::close(up[0]); ::close(up[1]); ::close(down[0]); ::close(down[1]);
    }

    // ---- the program starts again in its own place because the graphics driver hangs (driver_watch.hpp): from a thread that is not the cart's, and the next start knows nothing of it ----
    for (const bool told : {true, false}) {
        Saves s;
        in_child([&] {
            JitGuard g;
            g.init(s.dir);
            g.arm(K1, 2);
            s.write("launcher.booting", "booting\n");
            ember::pocket::set_boot_marker(s.dir + "/launcher.booting");
            if (told) std::thread([] { ember::pocket::forget_marker(); }).join();
            std::_Exit(86);
        });
        JitGuard g;
        g.init(s.dir);
        std::string why;
        check(g.quarantined(K1, &why) == !told && g.stale_marker(K1) == !told && g.last_run_broke() == !told, told ? "a restart that is not the cart's fault leaves no marker" : "control: without the word the marker is stale");
        check(s.has("launcher.booting") == !told, told ? "nor one against the launcher" : "control: nor does the launcher's go by itself");
        std::remove((s.dir + "/launcher.booting").c_str());
    }

    // ---- power cut / SIGKILL: a marker with no crash record costs one interpreter load and no strike ----
    {
        Saves s;
        s.write("jit.booting", K1 + "\n");
        JitGuard g;
        g.init(s.dir);
        check(g.strikes(K1) == 0, "a stale marker without a crash record is not a strike");
        std::string why;
        check(g.quarantined(K1, &why), "but it costs one interpreter load");
        check(!g.quarantined(K1, &why), "then the JIT again");
        check(!s.has("jit.booting"), "the stale marker is removed");
        // an orphan crash record (another key, or no marker) is discarded (a fresh saves dir: the stale marker above is not to pair with these)
        Saves so;
        so.write("jit.booting", K1 + "\n");
        so.write("jit.crashed", K2);
        JitGuard g2;
        g2.init(so.dir);
        check(g2.strikes(K1) == 0 && g2.strikes(K2) == 0 && !so.has("jit.crashed"), "a crash record naming another key is an orphan: no strike, removed");
        so.write("jit.crashed", K1);
        JitGuard g3;
        g3.init(so.dir);
        check(g3.strikes(K1) == 0 && !so.has("jit.crashed"), "a crash record without a marker is an orphan: no strike, removed");
        check(g.last_run_broke() && g2.last_run_broke() && g3.last_run_broke(), "a stale marker, a record of another key and a record alone each say that the last run broke");
        g3.init(so.dir);
        check(!g3.last_run_broke(), "and the start after that says nothing of it");
    }

    // ---- a stack overflow: the handler runs on the alternate stack, so the record is still written ----
#if !defined(__SANITIZE_ADDRESS__)
    {
        Saves s;
        const int st = in_child([&] {
            JitGuard g;
            g.init(s.dir);
            install_crash_handler();
            g.arm(K1);
            (void)recurse(0);
        });
        check(WIFSIGNALED(st) && (WTERMSIG(st) == SIGSEGV || WTERMSIG(st) == SIGBUS), "a runaway recursion dies of SIGSEGV/SIGBUS");
        check(s.has("jit.crashed") && s.read("jit.crashed") == K1, "stack overflow: the crash record is written (sigaltstack)");
    }
#endif

    // ---- SIGTERM: the loops end normally, the marker is cleared, no record, no strike ----
    {
        Saves s;
        const pid_t pid = fork();
        if (pid == 0) {
            JitGuard g;
            g.init(s.dir);
            install_signal_handlers();
            g.arm(K1);
            while (!g_quit_requested) ::usleep(2000);
            g.disarm();
            std::_Exit(0);
        }
        bool seen = false;
        for (int i = 0; i < 5000 && !seen; ++i) { seen = s.has("jit.booting"); if (!seen) ::usleep(2000); }
        check(seen, "SIGTERM case: the child armed the marker");
        ::kill(pid, SIGTERM);
        int st = 0;
        waitpid(pid, &st, 0);
        check(WIFEXITED(st) && WEXITSTATUS(st) == 0, "SIGTERM: the child exits 0 through its normal path");
        check(!s.has("jit.booting") && !s.has("jit.crashed"), "SIGTERM: no marker, no crash record");
        JitGuard g;
        g.init(s.dir);
        check(g.strikes(K1) == 0, "SIGTERM: no strike");
        std::string why;
        check(!g.quarantined(K1, &why), "SIGTERM: the next start uses the JIT");
    }

    // ---- code generation levels (plan_ARM_SPEED 4.1): a crash above level 0 moves the cart to level 0; a crash at level 0 is today's ----
    {
        Saves s;
        ::setenv("EMBER_POCKET_JIT_CLEAN_TICKS", "3", 1);
        {   // the marker names the level
            JitGuard g;
            g.init(s.dir);
            g.arm(K1, 2);
            check(s.read("jit.booting").size() > 8 && s.read("jit.booting").substr(s.read("jit.booting").size() - 8) == "\nlevel 2", "the marker names the level of the load");
            g.disarm();
            g.arm(K1);
            check(s.read("jit.booting").size() > 8 && s.read("jit.booting").substr(s.read("jit.booting").size() - 8) == "\nlevel 0", "the marker says level 0 by default");
            g.disarm();
        }
        // first crash, at level 2: level 0 from now on, no strike, no interpreter load
        const int st = in_child([&] {
            JitGuard g;
            g.init(s.dir);
            install_crash_handler();
            g.arm(K1, 2);
            std::raise(SIGSEGV);
        });
        check(WIFSIGNALED(st) && WTERMSIG(st) == SIGSEGV, "level 2 crash: the child dies of SIGSEGV");
        {
            JitGuard g;
            g.init(s.dir);
            std::string why;
            check(g.strikes(K1) == 0, "a crash at level 2 is not a strike");
            check(!g.quarantined(K1, &why) && g.interp_once_key().empty(), "a crash at level 2 costs no interpreter load");
            check(g.last_run_broke(), "but it says that the last run broke (the images of the carts go)");
            check(g.level0_only(K1) && !g.level0_only(K2) && !g.level0_only(K3), "the crashed key is at level 0, others are not");
            CartSource c;
            c.id = "cart";
            c.src = "source one";
            c.script_path = "x";
            BackendPolicy p;
            p.guard = &g;
            p.jit_level_spec = "2";
            BackendChoice ch = choose_backend(c, p);
            check(ch.jit && ch.level_spec == "0", "choose_backend: the JIT at level 0 for the crashed cart even with --jit-level 2");
            CartSource other = c;
            other.src = "source two";
            check(choose_backend(other, p).level_spec == "2", "another cart keeps the level asked for");
            p.jit_retry = true;
            check(choose_backend(c, p).level_spec == "2", "--jit-retry asks for the level again");
            p.jit_retry = false;
            c.from_embedded = true;
            check(choose_backend(c, p).jit && choose_backend(c, p).level_spec == "0", "an embedded cart is moved to level 0 too");
        }
        {   // the move survives a restart and 3 clean ticks at level 0 (the file keeps it)
            JitGuard g;
            g.init(s.dir);
            g.arm(K1, 0);
            for (int i = 0; i < 3; ++i) g.tick_clean();
            JitGuard g2;
            g2.init(s.dir);
            check(g2.level0_only(K1), "clean ticks at level 0 do not lift the move");
        }
        // second crash, now at level 0: today's behaviour (a strike, one load on the interpreter)
        const int st2 = in_child([&] {
            JitGuard g;
            g.init(s.dir);
            install_crash_handler();
            g.arm(K1, 0);
            std::raise(SIGSEGV);
        });
        check(WIFSIGNALED(st2), "level 0 crash: the child dies");
        {
            JitGuard g;
            g.init(s.dir);
            std::string why;
            check(g.strikes(K1) == 1, "a crash at level 0 is a strike");
            check(g.quarantined(K1, &why) && why == "crash with the JIT last time; retrying the JIT next time", "and one interpreter load: '" + why + "'");
            check(g.level0_only(K1), "the cart stays at level 0 after that");
        }
        // a list written by another build expires with the rest
        s.write("jit_quarantine.txt", "exe some-other-build\nlevel0 " + K1 + "\n");
        {
            JitGuard g;
            g.init(s.dir);
            check(!g.level0_only(K1), "another build's level 0 move is dropped on init");
        }
        // a stale marker without a crash record at level 2 (power cut): one interpreter load, no move
        s.write("jit_quarantine.txt", "exe " + exe_identity() + "\n");
        s.write("jit.booting", K1 + "\n0 0\nlevel 2\n");
        {
            JitGuard g;
            g.init(s.dir);
            std::string why;
            check(!g.level0_only(K1) && g.strikes(K1) == 0, "a power cut at level 2 is no move and no strike");
            check(g.quarantined(K1, &why), "a power cut costs one interpreter load");
        }
        // a marker from before the levels (two lines) with a crash record is today's strike
        s.write("jit.booting", K1 + "\n0 0\n");
        s.write("jit.crashed", K1);
        {
            JitGuard g;
            g.init(s.dir);
            check(g.strikes(K1) == 1 && !g.level0_only(K1), "an older marker with a crash record is a strike, not a move");
        }
        ::unsetenv("EMBER_POCKET_JIT_CLEAN_TICKS");
    }

    // ---- a hang (a stale marker, no crash record): the second one for the same cart is one strike at its level; a clean run between clears the count ----
    {
        Saves s;
        std::string why;
        // hang, interpreter, hang at level 2: the cart moves to level 0 (and keeps the JIT)
        s.write("jit.booting", K1 + "\n0 0\nlevel 2\n");
        { JitGuard g; g.init(s.dir);
          check(g.stale_marker(K1) && !g.level0_only(K1) && g.strikes(K1) == 0, "hang 1: remembered, no move, no strike");
          check(g.quarantined(K1, &why), "hang 1: one interpreter load"); }
        { JitGuard g; g.init(s.dir);   // the interpreter run armed nothing: no marker, the count stays
          check(g.stale_marker(K1) && g.quarantined(K1, &why) == false, "the interpreter run leaves the count (and the JIT is on again)"); }
        s.write("jit.booting", K1 + "\n0 0\nlevel 2\n");
        { JitGuard g; g.init(s.dir);
          check(g.level0_only(K1) && g.strikes(K1) == 0 && !g.stale_marker(K1), "hang 2 at level 2: the cart goes to level 0, no strike, the count is spent");
          check(!g.quarantined(K1, &why), "hang 2 at level 2: no interpreter load, the JIT at level 0"); }
        // hang, clean, hang: the second is a first again
        Saves s2;
        ::setenv("EMBER_POCKET_JIT_CLEAN_TICKS", "2", 1);
        s2.write("jit.booting", K1 + "\n0 0\nlevel 2\n");
        { JitGuard g; g.init(s2.dir); check(g.stale_marker(K1), "flat battery: remembered");
          g.arm(K1, 2); g.tick_clean(); g.tick_clean();
          check(!g.armed() && !g.stale_marker(K1), "a clean run clears the count"); }
        s2.write("jit.booting", K1 + "\n0 0\nlevel 2\n");
        { JitGuard g; g.init(s2.dir);
          check(!g.level0_only(K1) && g.strikes(K1) == 0 && g.stale_marker(K1) && g.quarantined(K1, &why), "hang, clean, hang: only one interpreter load, no move"); }
        // at level 0 the pair is a strike: then one interpreter load; two strikes keep the cart there
        Saves s3;
        s3.write("jit.booting", K1 + "\n0 0\nlevel 0\n");
        { JitGuard g; g.init(s3.dir); check(g.strikes(K1) == 0 && g.quarantined(K1, &why), "level 0, hang 1: an interpreter load"); }
        s3.write("jit.booting", K1 + "\n0 0\nlevel 0\n");
        { JitGuard g; g.init(s3.dir); check(g.strikes(K1) == 1 && g.quarantined(K1, &why), "level 0, hang 2: one strike and an interpreter load"); }
        for (int i = 0; i < 2; ++i) { s3.write("jit.booting", K1 + "\n0 0\nlevel 0\n"); JitGuard g; g.init(s3.dir); }
        { JitGuard g; g.init(s3.dir); check(g.strikes(K1) == 2 && g.quarantined(K1, &why) && g.quarantined(K1, &why), "four hangs at level 0: two strikes keep the cart on the interpreter"); }
        // another cart's stale marker is no partner
        Saves s4;
        s4.write("jit.booting", K1 + "\n0 0\nlevel 2\n");
        { JitGuard g; g.init(s4.dir); }
        s4.write("jit.booting", K2 + "\n0 0\nlevel 2\n");
        { JitGuard g; g.init(s4.dir); check(!g.level0_only(K1) && !g.level0_only(K2) && g.strikes(K2) == 0, "two carts, one hang each: no pair"); }
        ::unsetenv("EMBER_POCKET_JIT_CLEAN_TICKS");
    }

    std::printf("pocket_jit_guard_test: %d checks, %d failed\n", g_checks, g_fail);
    return tidy::done(g_fail ? 1 : 0);
}
