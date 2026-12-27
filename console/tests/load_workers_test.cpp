// load_workers_test.cpp - for_each_on (console/core/load_workers.hpp) when a helper cannot be started.
//
// A helper thread needs memory before it runs (the library's record of it). When that memory is not there, the call must go on with the helpers
// it has, or with none: every index is still done exactly once, or the failure comes back to the caller as an exception with no helper left
// running. It must never end the program, which is what a started thread does when it is destroyed before it is joined.
//
// The test replaces the global operator new so that the Nth allocation of the calling thread fails, for every N a call can reach.
#include "load_workers.hpp"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <string>
#include <thread>
#include <vector>

static std::atomic<long> g_fail_at{-1};   // the allocation of the watched thread that fails (counted down); -1: none
static std::atomic<bool> g_failed{false};
static std::thread::id g_watched;

static bool refuse_now() {
    if (g_fail_at.load(std::memory_order_relaxed) < 0 || std::this_thread::get_id() != g_watched) return false;
    if (g_fail_at.fetch_sub(1, std::memory_order_relaxed) != 0) return false;
    g_failed.store(true, std::memory_order_relaxed);
    return true;
}
void* operator new(std::size_t n) {
    if (refuse_now()) throw std::bad_alloc();
    if (void* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void* operator new[](std::size_t n) { return ::operator new(n); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

static int g_fail = 0, g_pass = 0;
static void check(bool c, const char* what, long at) {
    if (c) { ++g_pass; return; }
    ++g_fail;
    std::fprintf(stderr, "FAIL: %s (allocation %ld fails)\n", what, at);
}

int main() {
    using ember::console::for_each_on;
    g_watched = std::this_thread::get_id();
    static std::atomic<int> hit[400];
    int refused = 0, went_on = 0;
    for (long at = 0; at < 24; ++at) {
        for (auto& h : hit) h.store(0);
        std::atomic<int> own_runs{0};
        g_failed.store(false);
        bool threw = false, ok = false;
        g_fail_at.store(at);
        try {
            ok = for_each_on(6, 400, [&](size_t i) { hit[i].fetch_add(1); }, [&] { own_runs.fetch_add(1); });
        } catch (const std::bad_alloc&) {
            threw = true;
        }
        g_fail_at.store(-1);
        if (threw) {
            // (only before the first helper: afterwards nothing may come out of the call. That a helper is still running here would have ended
            // the program already.)
            ++refused;
            bool none = own_runs.load() == 0;
            for (auto& h : hit) none = none && h.load() == 0;
            check(none, "a call that refuses has done nothing", at);
        } else {
            if (g_failed.load()) ++went_on;
            bool once = true;
            for (auto& h : hit) once = once && h.load() == 1;
            check(ok && once && own_runs.load() == 1, "every index once and the own job once", at);
        }
    }
    check(went_on >= 1, "at least one call went on after a helper could not be started", -1);
    std::printf("load_workers_test: %d passed, %d failed (%d calls refused, %d went on with fewer helpers)\n", g_pass, g_fail, refused, went_on);
    return g_fail ? 1 : 0;
}
