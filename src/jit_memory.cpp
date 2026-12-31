#include "jit_memory.hpp"
#include "load_timing.hpp"
#include "platform.hpp"
#include "safety.hpp"
#include "trap_locs.hpp"   // GA-DIAG-04: debug_locs_unregister
#include <atomic>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <unordered_map>

namespace ember {

#if defined(EMBER_NO_JIT) || defined(EMBER_WASM_INTERP)
// ---- No-JIT / WebAssembly: the interpreter backend has no executable memory ----
// WASM (plan_WASM.md) has no user-allocated executable memory (no PROT_EXEC,
// no JIT). The ThinIR interpreter (src/thin_interp.cpp) never calls these —
// it walks a lowered ThinFunction in pure C++. These stubs exist only so the
// `ember` core lib LINKS (engine.cpp's dead finalize() + any .em loader path
// reference them). They are never called by the interpreter. Return nullptr /
// no-op so a dead caller fails cleanly rather than allocating a meaningless
// page. The platform layer (platform.cpp's EMBER_WASM_INTERP branch) provides
// the underlying alloc_rw/protect_rx stubs; we do NOT call them here (no point
// allocating a buffer that can never be executable).
void* alloc_executable(const std::vector<uint8_t>& /*code*/) { return nullptr; }
void* alloc_executable_rw(const std::vector<uint8_t>& /*code*/) { return nullptr; }
void* alloc_executable_rw(size_t /*size*/) { return nullptr; }
void* alloc_executable_image(size_t /*size*/) { return nullptr; }
bool seal_executable(void* /*ptr*/, size_t /*size*/) { return false; }
void free_executable(void* /*ptr*/) { /* no-op (never allocated) */ }

} // namespace ember

#else // !EMBER_NO_JIT && !EMBER_WASM_INTERP — the native JIT memory path

// Track the rounded allocation size for each executable page so free_executable
// can munmap the exact mapped length (POSIX munmap with size 0 is a no-op — a
// JIT-memory leak that this fixes, plan_MACOS_ARM64.md Phase 1). Windows
// VirtualFree(.., 0, MEM_RELEASE) ignores size, so the map is harmless there.
// The map is shared mutable container state: insert/erase/find/rehash race even
// on DIFFERENT keys, so every access is serialized by page_sizes_mutex (a
// concurrent compile/free from another thread of a distinct page still touches
// the same map — the earlier "distinct entries are safe" claim was wrong).
namespace {
std::unordered_map<void*, size_t>& page_sizes() {
    // Immortal: g_rt-style globals free JIT pages during static destruction.
    static auto* m = new std::unordered_map<void*, size_t>;
    return *m;
}
std::mutex& page_sizes_mutex() {
    static auto* mu = new std::mutex;
    return *mu;
}
// Overflow-checked page rounding delegates to platform::round_up_to_page
// (shared helper: rejects 0 + guards against `n + page_sz - 1` overflow for
// huge/malformed code sizes, which would wrap to a tiny length and mmap the
// wrong region). Returns 0 on overflow — the caller treats that as an
// allocation failure upstream.
inline size_t round_up_to_page(size_t n) {
    size_t out = 0;
    ember::platform::round_up_to_page(n, out);
    return out;
}
} // namespace

// The RSS failsafe reads /proc each time it runs; code pages grow memory by their size, so the check is made once per megabyte of
// code mapped (and on the first allocation), not once per function (a cart of 500 functions did 500 reads at load).
static void check_memory_for_code(size_t code_size) {
    static std::atomic<size_t> unchecked{SIZE_MAX / 2};
    if (code_size > (size_t(1) << 40)) { EMBER_LT(MemCheck); safety::check_memory_limit(); return; }   // (no real function: and the sum below must not wrap)
    const size_t mapped = (code_size + 4095) & ~size_t(4095);   // every mapping is whole pages at least
    const size_t u = unchecked.fetch_add(mapped, std::memory_order_relaxed) + mapped;
    if (u >= (size_t(1) << 20)) {
        // Only the thread that clears a threshold-crossing total triggers the check,
        // avoiding a lost reset or duplicate /proc reads when threads race.
        size_t expected = u;
        while (expected >= (size_t(1) << 20)) {
            if (unchecked.compare_exchange_weak(expected, 0, std::memory_order_relaxed)) {
                EMBER_LT(MemCheck);
                safety::check_memory_limit();
                break;
            }
        }
    }
}

void* alloc_executable(const std::vector<uint8_t>& code) {
    // SAFETY FAILSAFE: check process RSS before allocating another executable
    // page. Repeated compilation (hot reload, benchmarks, pass tests) can
    // accumulate executable + retained-byte memory; this stops unbounded JIT
    // memory growth before it exhausts host RAM.
    check_memory_for_code(code.size());
    void* mem;
    { EMBER_LT(AllocRw); mem = alloc_executable_rw(code); }
    if (!mem) return nullptr;
    bool sealed;
    { EMBER_LT(Seal); sealed = seal_executable(mem, code.size()); }
    if (!sealed) {
        size_t rounded;
        {
            std::lock_guard<std::mutex> lk(page_sizes_mutex());
            auto it = page_sizes().find(mem);
            rounded = (it != page_sizes().end()) ? it->second : round_up_to_page(code.size());
            if (it != page_sizes().end()) page_sizes().erase(it);
        }
        ember::platform::free_page(mem, rounded);
        return nullptr;
    }
    return mem;
}

// Two-phase: RW page, code copied in, NOT yet executable. Caller patches,
// then seal_executable() flips RX. On Apple Silicon the page is MAP_JIT and
// the calling thread is left write-enabled (alloc_rw toggled
// pthread_jit_write_protect_np(0)); seal_executable flips it to RX + flushes
// the icache. The post-seal patch path must wrap its writes in protect_rw
// (re-enable writes) then re-seal.
void* alloc_executable_rw(const std::vector<uint8_t>& code) {
    void* mem = alloc_executable_rw(code.size());
    if (mem) std::memcpy(mem, code.data(), code.size());
    return mem;
}

void* alloc_executable_rw(size_t size) {
    void* mem = ember::platform::alloc_rw(size);
    if (!mem) return nullptr;
    const size_t rounded = round_up_to_page(size);
    // Track the mapping BEFORE handing it out. The map insertion can throw
    // (bad_alloc / rehash); never let that leak a mapped RW page — or, on
    // Apple Silicon, leave this thread MAP_JIT write-enabled (alloc_rw flipped
    // the toggle): restore W^X, unmap, and report an allocation failure.
    try {
        std::lock_guard<std::mutex> lk(page_sizes_mutex());
        page_sizes()[mem] = rounded;
    } catch (...) {
        (void)ember::platform::protect_rx(mem, size);
        ember::platform::free_page(mem, rounded);
        return nullptr;
    }
    return mem;
}

void* alloc_executable_image(size_t size) {
    check_memory_for_code(size);
    EMBER_LT(AllocRw);
    return alloc_executable_rw(size);
}

// W^X seal: RW -> RX. After this the page is executable and NOT writable.
// On Apple Silicon this disables thread-local writes + invalidates the icache.
bool seal_executable(void* ptr, size_t size) {
    return ember::platform::protect_rx(ptr, size);
}

// Frees an allocation returned by alloc_executable / alloc_executable_rw.
// Passes the tracked rounded size so POSIX munmap frees the whole mapped
// region (the previous size-0 path leaked every JIT page on Linux/macOS).
void free_executable(void* ptr) {
    if (!ptr) return;
    debug_locs_unregister(ptr);   // GA-DIAG-04: a relaxed load when no --debug code is live
    size_t rounded;
    {
        std::lock_guard<std::mutex> lk(page_sizes_mutex());
        auto& sizes = page_sizes();
        auto it = sizes.find(ptr);
        rounded = (it != sizes.end()) ? it->second : 0;
        if (it != sizes.end()) sizes.erase(it);
    }
    // Windows ignores the size; POSIX needs the exact rounded length. If we
    // somehow have no tracked size (e.g. an external page), fall back to 0 —
    // Windows frees it; POSIX will leak that one page (logged nowhere; the
    // safety RSS cap still bounds total growth).
    ember::platform::free_page(ptr, rounded);
}

} // namespace ember

#endif // EMBER_NO_JIT / EMBER_WASM_INTERP (native JIT memory path)
