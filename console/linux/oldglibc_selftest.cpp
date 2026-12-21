// console/linux/oldglibc_selftest.cpp - run on the OLD glibc (QEMU with the buster sysroot, or the device) to prove the pieces the
// old-glibc build changed still work: C++ exceptions through the gcc 8 static unwinder (libgcc_eh.a), std::thread, the timed
// waits that fall back from pthread_*_clock*, std::random_device (-> arc4random in glibc_compat.c) and the shims themselves.
// Built only when EMBER_GLIBC_COMPAT is ON (target oldglibc_selftest). Prints one line per check and "oldglibc_selftest: ok".
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <mutex>
#include <random>
#include <set>
#include <stdexcept>
#include <thread>

extern "C" {
extern char __libc_single_threaded;
uint32_t arc4random(void);
void arc4random_buf(void*, size_t);
uint32_t arc4random_uniform(uint32_t);
}

static int fails = 0;
#define CHECK(c, what) do { const bool ok_ = (c); std::printf("  %-52s %s\n", what, ok_ ? "ok" : "FAIL"); if (!ok_) ++fails; } while (0)

struct Dtor { int* n; ~Dtor() { ++*n; } };
static void thrower(int depth, int* dtors) {
    Dtor d{dtors};
    if (depth == 0) throw std::runtime_error("boom");
    thrower(depth - 1, dtors);
}

int main() {
    CHECK(__libc_single_threaded == 0, "__libc_single_threaded shim is 0 (multi-threaded)");

    int dtors = 0; bool caught = false;
    try { thrower(20, &dtors); } catch (const std::runtime_error& e) { caught = std::string(e.what()) == "boom"; }
    CHECK(caught && dtors == 21, "exception unwinds 21 frames, runs destructors");

    std::exception_ptr ep;
    std::thread t([&] { try { thrower(5, &dtors); } catch (...) { ep = std::current_exception(); } });
    t.join();
    bool rethrown = false;
    try { if (ep) std::rethrow_exception(ep); } catch (const std::exception&) { rethrown = true; }
    CHECK(rethrown, "exception caught in a std::thread, rethrown on main");

    std::timed_mutex tm; tm.lock();
    bool got = true;
    std::thread t2([&] { got = tm.try_lock_for(std::chrono::milliseconds(30)); });
    t2.join(); tm.unlock();
    CHECK(!got, "timed_mutex try_lock_for times out (no pthread_mutex_clocklock)");

    std::mutex m; std::condition_variable cv; std::unique_lock<std::mutex> lk(m);
    const auto t0 = std::chrono::steady_clock::now();
    const bool woke = cv.wait_for(lk, std::chrono::milliseconds(40), [] { return false; });
    const auto dt = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    CHECK(!woke && dt >= 30 && dt < 2000, "condition_variable wait_for times out (no pthread_cond_clockwait)");
    lk.unlock();

    std::random_device rd; std::set<unsigned> seen;
    for (int i = 0; i < 16; ++i) seen.insert(rd());
    CHECK(seen.size() >= 14, "std::random_device yields varied values (arc4random shim)");

    uint8_t buf[64] = {}; arc4random_buf(buf, sizeof buf);
    int nz = 0; for (uint8_t b : buf) nz += b != 0;
    CHECK(nz > 40, "arc4random_buf fills 64 bytes");
    bool inrange = true; int hist[6] = {};
    for (int i = 0; i < 6000; ++i) { const uint32_t r = arc4random_uniform(6); if (r >= 6) inrange = false; else ++hist[r]; }
    bool spread = true; for (int h : hist) spread = spread && h > 800 && h < 1200;
    CHECK(inrange && spread && arc4random_uniform(0) == 0 && arc4random_uniform(1) == 0, "arc4random_uniform(6) in range and uniform-ish");
    (void)arc4random();

    std::printf("oldglibc_selftest: %s\n", fails ? "FAILED" : "ok");
    return fails ? 1 : 0;
}
