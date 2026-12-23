// cpu_clock.hpp - seconds of work the calling thread has done, for judging what a script costs against the sound it makes.
// Where the system keeps it (Linux, macOS) this is the thread's own CPU time, so a busy machine or a pre-empted thread does not
// make a cheap script look dear; on Windows it is the performance counter (wall time).
#pragma once

#if defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#else
#  include <time.h>
#endif

namespace fp {

inline double workSeconds() noexcept {
#if defined(_WIN32)
    static const double inv = [] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return 1.0 / double(f.QuadPart); }();
    LARGE_INTEGER n; QueryPerformanceCounter(&n);
    return double(n.QuadPart) * inv;
#else
    timespec ts {};
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
    return double(ts.tv_sec) + double(ts.tv_nsec) * 1e-9;
#endif
}

} // namespace fp
