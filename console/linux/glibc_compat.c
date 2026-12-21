/* console/linux/glibc_compat.c - glibc-2.28 link shims for the old-firmware Ember Pocket build.
 *
 * Compiled ONLY when EMBER_GLIBC_COMPAT is ON (toolchain-aarch64-rk3326-oldglibc.cmake, which builds against a glibc 2.28
 * sysroot). Never part of the x64, wasm, Windows, macOS or the normal arm64 build.
 *
 * Why: the cross g++ 12 on the build machine ships a static libstdc++.a that was built against glibc 2.36. A few of its objects
 * reference two symbols that a glibc 2.28 libc.so.6 (and so an old ArkOS/R36S-clone firmware) does not have:
 *     __libc_single_threaded   (glibc 2.32)   used by guard.o, ios_init.o, locale*.o, pool_allocator.o ... (atomic-or-not choice)
 *     arc4random               (glibc 2.36)   used by std::random_device's default engine (random.o)
 * Unresolved at link time against a 2.28 sysroot, or (worse) versioned GLIBC_2.32/2.36 at run time -> the device's loader says
 * "version `GLIBC_2.36' not found" and the port never starts. Defining them HERE, in the executable, makes them local to it.
 *
 * Each shim, and why it is safe:
 *
 *  - __libc_single_threaded = 0.  glibc sets it to 1 only while the process has never created a thread, so libstdc++ may skip
 *    atomic instructions. Reporting 0 ("possibly multi-threaded") is always a correct answer: libstdc++ then uses the atomic
 *    paths it uses on every older glibc. The cost is a few uncontended atomics. It must never be 1: Ember Pocket creates threads
 *    (SDL audio, the market worker). It is a `char` in glibc's <sys/single_threaded.h>; we match that.
 *
 *  - arc4random / arc4random_buf / arc4random_uniform.  glibc 2.36 implements these over getrandom(2). We do the same: the raw
 *    getrandom syscall (not the libc wrapper: a 2.28 libc has the wrapper since 2.25, but the syscall is explicit and never
 *    blocks on early boot: GRND_NONBLOCK), and when it fails (ENOSYS on a kernel < 3.17, EAGAIN before the pool is seeded) the
 *    /dev/urandom device. If both fail the process gets no weak value: it aborts, the same as glibc's arc4random does when it
 *    has no entropy,
 *    because a silent predictable "random" would be worse. Only libstdc++'s std::random_device reaches it, so it is a cold path.
 *    arc4random_uniform uses the unbiased rejection method of the OpenBSD original.
 *
 * If a future libstdc++ pulls another post-2.28 symbol, the link or `readelf -V` check in the roadmap will name it; add it here
 * with the same justification.
 */
#if defined(__linux__)

#define _GNU_SOURCE 1
#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <unistd.h>

/* glibc declares it `extern char __libc_single_threaded;` (sys/single_threaded.h, 2.32+). 0 = may be multi-threaded. */
char __libc_single_threaded = 0;

static int ember_getrandom_fill(void* buf, size_t len) {
    unsigned char* p = (unsigned char*)buf;
    size_t done = 0;
#if defined(SYS_getrandom)
    static int have_syscall = 1;
    while (have_syscall && done < len) {
        /* flags = GRND_NONBLOCK (0x1): never sleep in early boot; the /dev/urandom path below then takes over. */
        long n = syscall(SYS_getrandom, p + done, len - done, 0x1u);
        if (n > 0) { done += (size_t)n; continue; }
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && errno == ENOSYS) have_syscall = 0;
        break;
    }
#endif
    if (done == len) return 0;
    int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    while (done < len) {
        ssize_t n = read(fd, p + done, len - done);
        if (n > 0) { done += (size_t)n; continue; }
        if (n < 0 && errno == EINTR) continue;
        break;
    }
    close(fd);
    return done == len ? 0 : -1;
}

void arc4random_buf(void* buf, size_t len) {
    if (len == 0) return;
    if (ember_getrandom_fill(buf, len) != 0) abort();
}

uint32_t arc4random(void) {
    uint32_t v;
    arc4random_buf(&v, sizeof v);
    return v;
}

uint32_t arc4random_uniform(uint32_t upper_bound) {
    if (upper_bound < 2) return 0;
    /* 2^32 mod upper_bound: reject the low `min` values so every residue is equally likely (OpenBSD's method). */
    uint32_t min = (uint32_t)(-upper_bound) % upper_bound;
    uint32_t r;
    do { r = arc4random(); } while (r < min);
    return r % upper_bound;
}

#endif /* __linux__ */
