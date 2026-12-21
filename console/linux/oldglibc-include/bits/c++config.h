// console/linux/oldglibc-include/bits/c++config.h - old-glibc (2.28) shim for the build machine's libstdc++ headers.
//
// Used ONLY by toolchain-aarch64-rk3326-oldglibc.cmake (it puts this directory ahead of the libstdc++ one in the C++ include
// list). The cross g++ 12's own <bits/c++config.h> was configured against glibc 2.36 and so declares features that a glibc
// 2.28 <pthread.h>/<stdlib.h> lacks, which makes <mutex>, <shared_mutex> and <condition_variable> fail to compile
// ('pthread_mutex_clocklock' was not declared). Take the real header, then switch those features off: the headers then use their
// portable fallbacks (pthread_mutex_timedlock / pthread_cond_timedwait with CLOCK_REALTIME), which every glibc has.
//
// glibc 2.30 added: pthread_mutex_clocklock, pthread_cond_clockwait, pthread_rwlock_clockrdlock/clockwrlock.
// glibc 2.36 added: arc4random (the libstdc++.a random.o call is satisfied by console/linux/glibc_compat.c instead).
#include_next <bits/c++config.h>

#ifndef EMBER_OLDGLIBC_CXXCONFIG_H
#define EMBER_OLDGLIBC_CXXCONFIG_H
#undef _GLIBCXX_USE_PTHREAD_MUTEX_CLOCKLOCK
#undef _GLIBCXX_USE_PTHREAD_COND_CLOCKWAIT
#undef _GLIBCXX_USE_PTHREAD_RWLOCK_CLOCKLOCK
#undef _GLIBCXX_HAVE_ARC4RANDOM
#endif
