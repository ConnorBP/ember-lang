#include "vst3_abi.hpp"

#ifdef EMBER_USE_EXTERNAL_VST3_SDK
#include "public.sdk/source/main/moduleinit.h"

namespace {
Steinberg::ModuleInitializer emberVst3ModuleInit([] {});
Steinberg::ModuleTerminator emberVst3ModuleExit([] {});
} // namespace
#else

#include <atomic>
#include "safety.hpp"

namespace {
std::atomic<int> g_module_init_count {0};
} // namespace

#if defined(_WIN32)
SMTG_EXPORT_SYMBOL bool InitDll() {
    ember::safety::disable_memory_failsafe();   // never judge or abort the host process
    g_module_init_count.fetch_add(1, std::memory_order_acq_rel);
    return true;
}

SMTG_EXPORT_SYMBOL bool ExitDll() {
    g_module_init_count.fetch_sub(1, std::memory_order_acq_rel);
    return true;
}
#elif defined(__APPLE__)
SMTG_EXPORT_SYMBOL bool bundleEntry(void*) {
    ember::safety::disable_memory_failsafe();   // never judge or abort the host process
    g_module_init_count.fetch_add(1, std::memory_order_acq_rel);
    return true;
}

SMTG_EXPORT_SYMBOL bool bundleExit() {
    g_module_init_count.fetch_sub(1, std::memory_order_acq_rel);
    return true;
}
#else
SMTG_EXPORT_SYMBOL bool ModuleEntry(void*) {
    ember::safety::disable_memory_failsafe();   // never judge or abort the host process
    g_module_init_count.fetch_add(1, std::memory_order_acq_rel);
    return true;
}

SMTG_EXPORT_SYMBOL bool ModuleExit() {
    g_module_init_count.fetch_sub(1, std::memory_order_acq_rel);
    return true;
}
#endif

#endif
