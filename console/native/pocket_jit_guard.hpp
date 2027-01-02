// console/native/pocket_jit_guard.hpp - the JIT quarantine marker (docs/planning/plan_CONSOLE_JIT.md 4.7, section 13).
//
// The native frontends run carts on the JIT. A JIT fault (a bad emit, a stack overflow in JIT frames) kills the process,
// so before every JIT load the guard writes `jit.booting` (the cart's key) into the saves dir and clears it on a clean
// exit or after 300 clean ticks. A fatal signal while armed writes `jit.crashed` (async-signal-safe) and re-raises. The
// next start finds the stale marker: that cart loads ONCE on the interpreter; when a crash record names the same key
// it is a strike, and two strikes keep the cart on the interpreter (jit_quarantine.txt) until the executable changes,
// the cart's source changes, or --jit-retry. A stale marker without a crash record (power cut, SIGKILL, a hang) costs one
// interpreter load and no strike; the SECOND such marker for the same cart counts as one strike at the level it was made at (above
// level 0: the cart moves to level 0; at level 0: a strike, so one interpreter load and two of them keep the cart there). A clean
// run (300 ticks) between the two clears the first, so a flat battery now and then does no harm: a game that hangs for good no longer
// alternates hang, interpreter, hang for ever. SDL-free; shared by every native frontend.
//
// Code generation levels (docs/planning/plan_ARM_SPEED.md 4.1): the marker also names the level the load was made at. A crash with a
// level above 0 does not count as a strike: it moves that cart to level 0 (kept in jit_quarantine.txt as "level0 <key>", until the
// executable or the cart changes, or --jit-retry), and the cart's next load is on the JIT at level 0. Only a crash at level 0 goes the
// way above (one load on the interpreter, two strikes keep it there), so the first crash costs a player the speed-up and the
// second the JIT. The 300 clean ticks never lift the move: a cart that crashed at level 2 stays at level 0.
#pragma once

#include <cstddef>
#include <map>
#include <set>
#include <string>

namespace ember::pocket {

// sha256 of a cart's text in hex; the last one is remembered (any thread may ask).
std::string cart_text_sha256(const std::string& src);

// The key of a JIT load: sha256(source) + " " + cart id. A changed source is a new key, so an updated cart gets the JIT.
std::string jit_key(const std::string& id, const std::string& src);

// The sha256 of the running executable's bytes (/proc/self/exe, or the _NSGetExecutablePath file on macOS; "unknown" when
// unreadable or elsewhere), computed once. A copy of the same binary keeps its identity (the packaged launcher copies the
// binary to a fresh RAM directory per launch); an entry list written by another build is dropped (an update retries every
// cart on the JIT).
std::string exe_identity();
// The same identity for any file (exposed for the tests).
std::string file_identity(const std::string& path);

class JitGuard {
public:
    ~JitGuard() = default;
    // Once at start: load and expire the list, then settle a stale marker left by the previous process. Creates the
    // saves dir when it is missing so a fresh install is protected from its first boot. A marker whose owner (the pid on its
    // second line) is still running belongs to another instance: it is left alone and is not a crash.
    void init(const std::string& saves_dir);
    // True when `key` must run on the interpreter; `reason` says why. Two strikes: persistent. A key that crashed last time
    // (or left a stale marker): once. Consumes the "once".
    bool quarantined(const std::string& key, std::string* reason);
    // Before ec_load of a JIT load: arm the crash handler's buffers, then write and fsync jit.booting. A marker that cannot
    // be written warns once on stderr and the JIT is still used. `level` is the code generation level of the load (0 plain; 1, 2 and
    // 3 for a list of option words are all "above 0").
    void arm(const std::string& key, int level = 0);
    // True when a crash at a level above 0 moved `key` to level 0: its loads must be made at level 0.
    bool level0_only(const std::string& key) const { return level0_.count(key) != 0; }
    // After every frontend tick that returned 0 while armed; at clean_ticks (300, or EMBER_POCKET_JIT_CLEAN_TICKS) forgets the
    // key's strikes and disarms.
    void tick_clean();
    // Clears the marker (a clean switch, a failed load, a fallback, exit). Strikes stay.
    void disarm();
    bool armed() const { return armed_; }
    // The key whose JIT load crashed (or left a stale marker) at the previous run and has not been consumed yet.
    const std::string& interp_once_key() const { return interp_once_; }
    // True when init found that the last run ended in a crash or was cut off while a cart was on the JIT, whatever that costs the cart (an interpreter load, a strike, the move to level 0)
    // and at whatever level it was: nothing that run left behind and that code is made from is to be used again (the images of the carts, cart_store.hpp).
    bool last_run_broke() const { return broke_; }
    int strikes(const std::string& key) const;
    // True when `key` has one stale marker without a crash record on file (kept in jit_quarantine.txt as "stale <key>").
    bool stale_marker(const std::string& key) const { return stale_.count(key) != 0; }
    // Paths, for tests.
    std::string booting_path() const;
    std::string crashed_path() const;
    std::string quarantine_path() const;
    const std::string& saves_dir() const { return dir_; }
    // Disarms on destruction of this scope (every return of pocket_main).
    struct Scope {
        explicit Scope(JitGuard& g) : g_(g) {}
        ~Scope() { g_.disarm(); }
        JitGuard& g_;
    };

private:
    void load_list();
    void save_list();
    void read_clean_ticks();
    std::string dir_;
    bool usable_ = false;
    bool warned_ = false;
    bool armed_ = false;
    bool broke_ = false;
    std::string key_;            // the armed key
    std::set<std::string> level0_;   // keys that crashed above level 0 (persistent)
    std::set<std::string> stale_;    // keys with one stale marker without a crash record (a hang, a power cut): the second one is a strike
    std::string interp_once_;
    int clean_ = 0;
    int clean_ticks_ = 300;
    std::map<std::string, int> strikes_;
};

// SIGSEGV, SIGBUS, SIGILL, SIGFPE and SIGABRT while a JitGuard is armed: write jit.crashed (open/write/fsync/close,
// async-signal-safe) then re-raise with the default action, so the exit status and core dumps are unchanged. Runs on a
// sigaltstack (a JIT stack overflow is the likeliest crash). Call once (install_signal_handlers does).
void install_crash_handler();
// Called first by the crash handler, in the thread that crashed: what somebody else wants to note (the display: a graphics driver that crashes, console/display/display_way.hpp). Only what a
// signal handler may do. True: it was not the cart's, and the cart's record and mark are left out.
void set_crash_note(bool (*fn)());
// The marks of a start that did not come to its end, jit.booting and the launcher's own (set_boot_marker; empty: it is gone), are taken away without a word, from any thread: the program
// is about to start again in its own place for a reason that is neither the cart's nor the launcher's (a hanging graphics driver).
void forget_marker();
void set_boot_marker(const std::string& path);
// The alternate signal stack of the calling thread (a thread other than the main one that may run cart code: the loader thread of a windowed start).
void install_thread_altstack();
// SS_DISABLE for the calling thread's alternate signal stack: the last thing a thread that called install_thread_altstack does.
void remove_thread_altstack();

}  // namespace ember::pocket
