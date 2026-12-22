// safety_failsafe_test - the RSS failsafe (src/safety.*): its default is unchanged (it aborts the process), and a host of the library can turn it
// off for good or replace what it does. A growth of real, touched memory is the trigger; the limit is lowered to 64 MiB so the test stays small.
// On POSIX the default and the opt-outs are each run in a child process, so that "it aborts" is observed as a death by SIGABRT (the control),
// and "it does not" as a normal exit with the memory still held.
#include "safety.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>

#if !defined(_WIN32)
#include <sys/wait.h>
#include <unistd.h>
#endif

using namespace ember::safety;

static int g_fail = 0;
static void check(bool ok, const char* what) { std::printf("%s %s\n", ok ? "PASS" : "FAIL", what); if (!ok) ++g_fail; }

static int g_hits = 0;
static size_t g_lastGrowth = 0;
static void onBreach(size_t growth, size_t, size_t, size_t) { ++g_hits; g_lastGrowth = growth; }

// memory the compiler cannot prove unused (a compiler may drop an allocation whose contents are never needed, and a system may compress
// pages that are all one value; so the pages are filled with changing values and the pointer is kept in a volatile global)
static char* volatile g_keep[16];
static int g_kept = 0;
static void growBy(size_t mb) {
    const size_t n = mb << 20;
    char* p = static_cast<char*>(std::malloc(n));
    for (size_t i = 0; i < n; i += 4096) { p[i] = char(i >> 12); p[i + 1] = char(i * 2654435761u >> 24); }
    if (g_kept < 16) g_keep[g_kept++] = p;
}
// take a baseline, grow the process by `mb` MiB of touched memory, and check once
static void growAndCheck(size_t mb) {
    check_memory_limit();                                   // the baseline
    growBy(mb);
    check_memory_limit();
}

#if !defined(_WIN32)
// 0 = exited normally, otherwise the signal that killed it
static int inChild(void (*fn)()) {
    fflush(stdout);
    const pid_t pid = fork();
    if (pid == 0) { fn(); _exit(0); }
    int st = 0; waitpid(pid, &st, 0);
    return WIFSIGNALED(st) ? WTERMSIG(st) : 0;
}
static void childDefault()  { set_memory_limit_kb(64 * 1024); growAndCheck(128); }
static void childDisabled() { set_memory_limit_kb(64 * 1024); disable_memory_failsafe(); growAndCheck(128); }
static void childDisabledFirst() { disable_memory_failsafe(); set_memory_limit_kb(64 * 1024); growAndCheck(128); }   // a later set_memory_limit_kb cannot turn it back on
static void childZero() { set_memory_limit_kb(0); growAndCheck(128); }
static void childHandler() { set_memory_limit_kb(64 * 1024); set_memory_failsafe_handler(onBreach); growAndCheck(128); if (g_hits != 1) _exit(7); }
#endif

int main() {
    check(!memory_failsafe_disabled(), "the failsafe is on by default");
#if !defined(_WIN32)
    check(inChild(childDefault) == SIGABRT, "control: the default failsafe aborts a process that grew past its limit");
    check(inChild(childZero) == 0, "a limit of 0 still turns the check off (unchanged)");
    check(inChild(childDisabled) == 0, "disable_memory_failsafe(): the same growth does not abort");
    check(inChild(childDisabledFirst) == 0, "disable_memory_failsafe() is permanent: a later set_memory_limit_kb does not turn it back on");
    check(inChild(childHandler) == 0, "a handler replaces the abort: it is called once and the process goes on");
#endif
    // in this process: the handler sees the breach; disabling stops it
    set_memory_limit_kb(64 * 1024);
    set_memory_failsafe_handler(onBreach);
    growAndCheck(128);
    check(g_hits == 1 && g_lastGrowth > 64 * 1024, "the handler is told the growth (more than the limit)");
    disable_memory_failsafe();
    check(memory_failsafe_disabled(), "disable_memory_failsafe() is reported");
    growAndCheck(128);
    check(g_hits == 1, "once disabled, even a handler is no longer called");
    set_memory_limit_kb(1);
    growAndCheck(32);
    check(g_hits == 1, "and a new limit does not bring it back");
    std::printf("safety_failsafe_test: %d failed\n", g_fail);
    return g_fail ? 1 : 0;
}
