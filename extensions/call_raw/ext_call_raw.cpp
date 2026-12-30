// ext_call_raw.cpp - ember extension: raw x64 execution natives.
//
// Implements three PERM_FFI-gated natives that together bridge the
// self-hosted ember codegen's output to actual execution:
//
//   make_executable(bytes: i64) -> i64
//       Takes an array<u8> handle (the codegen's x64 byte buffer), copies the
//       bytes to a W^X executable page (alloc_executable_rw -> seal_executable),
//       and returns the entry pointer as an i64 (0 on failure). The returned
//       pointer is RX (not writable) and lives until free_executable_ptr is
//       called on it. The entry is the FIRST byte of the buffer — i.e. the
//       first function's prologue (the self-hosted codegen lays functions out
//       in declaration order, so a single-fn program's entry is at offset 0).
//
//   call_raw(fn_ptr: i64, arg: i64) -> i64
//       Casts fn_ptr to int64_t(*)(int64_t) and calls it with arg. Returns the
//       callee's i64 return value. A null or garbage fn_ptr crashes the process
//       (the same posture as a C function-pointer dereference — see the
//       header's SECURITY POSTURE: raw capability, not policy).
//
//   free_executable_ptr(ptr: i64) -> void
//       Frees a page returned by make_executable (via free_executable). A
//       script that mints executable pages should free them when done; a
//       long-lived host may instead let them live until unload (the host's
//       reset path does not track them — they are raw VirtualAlloc pages, not
//       extension-slot objects).
//
// These three are the natives the self-hosting milestone
// (docs/planning/plan_SELF_HOSTING.md Stage 4) identified as the gap: they let
// the ember-written codegen's output be EXECUTED — codegen produces x64 bytes
// in array<u8> -> make_executable copies them to an RX page -> call_raw invokes
// the entry point -> free_executable_ptr releases the page. See
// ext_call_raw.hpp for the full framing.
//
// Stateless (no host slot vector); reset() is a no-op (the executable pages
// are owned by the caller via free_executable_ptr, not by this extension).
#include "ext_call_raw.hpp"
#include "ast.hpp"                  // type_i64, type_void, bind_handle
#include "binding_builder.hpp"      // BindingBuilder, PERM_FFI
#include <optional>
#include "ext_array.hpp"            // ext_array::copy_bytes/get_bytes, register_natives
#include "../string/ext_string.hpp" // ext_string::copy
#include "jit_memory.hpp"           // alloc_executable, free_executable
#include "runtime_extension_state.hpp" // CoroCtx
#include "handle_table.hpp"       // generation-tagged handles (GA-SAFE-03)

#if defined(_WIN32)
#include <windows.h>
#elif (defined(__APPLE__) && defined(__aarch64__)) || (defined(__linux__) && (defined(__x86_64__) || defined(__aarch64__)))
#define EMBER_SH_CORO_POSIX_CTX 1
#include <sys/mman.h>
#include <unistd.h>
#endif

#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

using namespace ember;  // BindingBuilder, type_* singletons

namespace ember::ext_call_raw {

// call_raw(fn_ptr: i64, arg: i64) -> i64
// Cast fn_ptr to int64_t(*)(int64_t) and call it with arg. Returns the
// callee's i64 return value. A null or garbage fn_ptr crashes the process
// (the same posture as a C function-pointer dereference — see the header's
// SECURITY POSTURE: raw capability, not policy).
//
// The cast + call is a single C-level reinterpret_cast + indirect call. The
// Win64 / SysV calling convention for an int64_t(*)(int64_t) matches the
// ember i64->i64 call shape exactly (first int arg in rcx/rdi, return in
// rax), so no trampoline is needed — the native IS the call.
static int64_t n_call_raw(int64_t fn_ptr, int64_t arg) {
    using Fn = int64_t(*)(int64_t);
    // Security guard: reject null/garbage fn_ptr instead of crashing the process
    // (audit MEDIUM finding — the original design deliberately crashed, but a
    // recoverable error is safer for a scripting language). Returns INT64_MIN
    // as a sentinel error value (same convention as thread_join trap signal).
    if (fn_ptr == 0) {
        return INT64_MIN;  // null function pointer — recoverable error
    }
    Fn f = reinterpret_cast<Fn>(fn_ptr);
    return f(arg);
}

// make_executable(bytes: i64) -> i64
// Takes an array<u8> handle (the codegen's byte buffer), copies the bytes to a
// W^X executable page, and returns the entry pointer as an i64 (0 on failure).
// The returned page is RX (sealed, not writable) and owned by the caller until
// free_executable_ptr is called on it.
//
// The entry is the first byte of the buffer — i.e. the first function's
// prologue. The self-hosted codegen lays functions out in declaration order,
// so for a single-fn program the entry is at offset 0. (Multi-fn programs with
// calls use a placeholder fn-address that the host would patch at JIT time;
// make_executable does NOT patch placeholders, so a program that calls other
// fns would branch to address 0. The execution demo uses a single self-
// contained fn — pure arithmetic, no calls — whose bytes are directly
// executable.)
static int64_t n_make_executable(int64_t bytes_handle) {
    std::vector<uint8_t> code;
    if (!ext_array::copy_bytes(bytes_handle, code) || code.empty()) {
        return 0;  // invalid handle or empty buffer -> no page
    }
    void* page = alloc_executable(code);  // RW -> memcpy -> seal RX (one-shot)
    return int64_t(page);                 // 0 (nullptr) on alloc/seal failure
}

// free_executable_ptr(ptr: i64) -> void
// Frees a page returned by make_executable. Safe to call with 0 (free_executable
// is a no-op on nullptr). Calling with a non-page i64 is UB (same posture as
// free() on a garbage pointer) — the caller is expected to pass exactly what
// make_executable returned.
static void sh_coro_cleanup_all();

static void n_free_executable_ptr(int64_t ptr) {
    sh_coro_cleanup_all();
    free_executable(reinterpret_cast<void*>(ptr));
}

// native_target_arch() -> i64
// Returns the host machine's architecture so the self-hosted codegen can
// auto-target it: 0 = x86-64, 1 = aarch64. This lets self_hosted/codegen.ember
// emit target-correct bytes (x64 vs ARM64) with NO test edits — the pipeline
// detects the host at runtime and selects the emit path. PERM_FFI-gated
// (same surface as the rest of this extension; runs under --ffi).
static int64_t n_native_target_arch() {
#if defined(__aarch64__) || defined(_M_ARM64)
    return 1;
#elif defined(__linux__) && defined(__x86_64__)
    return 2;
#else
    return 0;
#endif
}

// array_data_ptr(arr_handle: i64) -> i64
// Returns the raw RW backing data pointer of an ext_array handle (0 on invalid
// or empty handle). Used by self-hosted codegen to back globals in stable RW
// host memory (since make_executable seals the code buffer RX).
// The raw pointer escaping the store lock is this native's purpose (PERM_FFI
// only: it is as unsafe as the rest of call_raw); the script must not resize or
// free the array while the pointer is in use.
static int64_t n_array_data_ptr(int64_t arr_handle) {
    uint8_t* data = nullptr;
    int64_t  len  = 0;
    if (!ext_array::get_bytes(arr_handle, &data, &len) || !data || len <= 0) {
        return 0;
    }
    return reinterpret_cast<int64_t>(data);
}

// Audited C-ABI math helpers exposed via native_symbol_addr(). Each matches
// the platform's standard C calling convention (Win64 / Linux SysV x64 /
// AAPCS64) 1:1 so self-hosted compiled code can call them directly.
extern "C" {
    static int64_t sh_abs_i64(int64_t v) {
        return v < 0 ? static_cast<int64_t>(uint64_t(0) - static_cast<uint64_t>(v)) : v;
    }
    static int64_t sh_min_i64(int64_t a, int64_t b) { return a < b ? a : b; }
    static int64_t sh_max_i64(int64_t a, int64_t b) { return a > b ? a : b; }
    static int64_t sh_clamp_i64(int64_t v, int64_t lo, int64_t hi) {
        return v < lo ? lo : (v > hi ? hi : v);
    }
    static double sh_sqrt_f64(double v) { return std::sqrt(v); }
    static double sh_sin_f64(double v)  { return std::sin(v); }
    static double sh_cos_f64(double v)  { return std::cos(v); }
    static double sh_pow_f64(double b, double e) { return std::pow(b, e); }
    static double sh_floor_f64(double v) { return std::floor(v); }
    static double sh_ceil_f64(double v)  { return std::ceil(v); }
    static double sh_abs_f64(double v)   { return std::fabs(v); }

#if defined(EMBER_SH_CORO_POSIX_CTX)
    void ember_ctx_switch(ember::CoroCtx* from, ember::CoroCtx* to) noexcept;
#endif
}

// -----------------------------------------------------------------------------
// Self-hosted cooperative coroutine runtime (Win32 Fibers / POSIX ember_ctx_switch)
// Exposed to self-hosted compiled code via audited_native_symbols():
//   sh_coro_start(trampoline_ptr, fn_id, arg) -> handle (1-based, 0 on error)
//   sh_coro_next(handle) -> i64
//   sh_coro_done(handle) -> i64 (0/1)
//   sh_coro_yield(value) -> i64
// -----------------------------------------------------------------------------
struct ShCoroutine {
    void*   trampoline  = nullptr;
    int64_t fn_id       = 0;
    int64_t arg         = 0;
    int64_t yield_value = 0;
    bool    in_use      = false;
    bool    done        = false;
    bool    running     = false;
    ShCoroutine* caller = nullptr;
#if defined(_WIN32)
    void*   fiber        = nullptr;
    void*   caller_fiber = nullptr;
#elif defined(EMBER_SH_CORO_POSIX_CTX)
    void*          stack      = nullptr;
    size_t         stack_size = 0;
    ember::CoroCtx coro_ctx{};
    ember::CoroCtx caller_ctx{};
#endif
};

// Generation-tagged handles (src/handle_table.hpp), one table per OS thread (a
// shared-coroutine handle only ever resolves on the thread that started it).
// The slots are shared_ptr: sh_coro_next keeps its coroutine alive across the
// fiber switch, and no switch ever runs under the table mutex.
static thread_local HandleTable<std::shared_ptr<ShCoroutine>> g_sh_coros;
static thread_local ShCoroutine* g_sh_current_coro = nullptr;

static void sh_coro_retire(ShCoroutine* co) {
    if (!co) return;
#if defined(_WIN32)
    if (co->fiber) { DeleteFiber(co->fiber); co->fiber = nullptr; }
#elif defined(EMBER_SH_CORO_POSIX_CTX)
    if (co->stack && co->stack_size) {
        munmap(co->stack, co->stack_size);
        co->stack = nullptr;
        co->stack_size = 0;
    }
#endif
}

static void sh_coro_cleanup_all() {
    if (g_sh_current_coro != nullptr) return;
    g_sh_coros.reset_with([](std::shared_ptr<ShCoroutine>& c) {
        if (c) {
            sh_coro_retire(c.get());
            c->in_use = false;
        }
    });
}

#if defined(EMBER_SH_CORO_POSIX_CTX)
extern "C" void sh_coro_trampoline_posix() {
    ShCoroutine* co = g_sh_current_coro;
    using TrampFn = int64_t(*)(int64_t, int64_t);
    int64_t result = reinterpret_cast<TrampFn>(co->trampoline)(co->fn_id, co->arg);
    co->yield_value = result;
    co->done = true;
    co->running = false;
    g_sh_current_coro = co->caller;
    ember_ctx_switch(&co->coro_ctx, &co->caller_ctx);
    std::terminate();
}
#elif defined(_WIN32)
static void WINAPI sh_coro_trampoline_win(PVOID lpParameter) {
    ShCoroutine* co = static_cast<ShCoroutine*>(lpParameter);
    using TrampFn = int64_t(*)(int64_t, int64_t);
    int64_t result = reinterpret_cast<TrampFn>(co->trampoline)(co->fn_id, co->arg);
    co->yield_value = result;
    co->done = true;
    co->running = false;
    void* caller = co->caller_fiber;
    g_sh_current_coro = co->caller;
    SwitchToFiber(caller);
    std::terminate();
}
#endif

extern "C" {
    static int64_t sh_coro_start(int64_t trampoline_ptr, int64_t fn_id, int64_t arg) {
        if (trampoline_ptr == 0 || fn_id <= 0) return 0;
        if (g_sh_coros.live() >= 1024) return 0;
        std::shared_ptr<ShCoroutine> fresh;
        try { fresh = std::make_shared<ShCoroutine>(); } catch (...) { return 0; }
        ShCoroutine* co = fresh.get();
        co->trampoline  = reinterpret_cast<void*>(trampoline_ptr);
        co->fn_id       = fn_id;
        co->arg         = arg;
        co->yield_value = 0;
        co->in_use      = true;
        co->done        = false;
        co->running     = false;
#if defined(_WIN32)
        if (!IsThreadAFiber()) {
            if (!ConvertThreadToFiber(nullptr)) return 0;
        }
        constexpr size_t kShCoroStackBytes = size_t(2) << 20;
        co->fiber = CreateFiberEx(0, kShCoroStackBytes, FIBER_FLAG_FLOAT_SWITCH,
                                  sh_coro_trampoline_win, co);
        if (!co->fiber) return 0;
#elif defined(EMBER_SH_CORO_POSIX_CTX)
        size_t page = size_t(sysconf(_SC_PAGESIZE));
        if (page == 0) page = 4096;
        size_t usable = size_t(2) << 20;
        if (usable % page) usable = (usable / page + 1) * page;
        size_t guard = page * 4;
        size_t sz = usable + guard;
        void* stk = mmap(nullptr, sz, PROT_READ | PROT_WRITE,
                         MAP_PRIVATE | MAP_ANON, -1, 0);
        if (stk == MAP_FAILED || !stk || mprotect(stk, guard, PROT_NONE) != 0) {
            if (stk != MAP_FAILED && stk) munmap(stk, sz);
            return 0;
        }
        co->stack      = stk;
        co->stack_size = sz;
        uintptr_t top = reinterpret_cast<uintptr_t>(static_cast<char*>(stk) + sz);
        top &= ~uintptr_t(15);
        co->coro_ctx   = ember::CoroCtx{};
        co->caller_ctx = ember::CoroCtx{};
#if defined(__aarch64__) && (defined(__APPLE__) || defined(__linux__))
        co->coro_ctx.regs[11] = reinterpret_cast<int64_t>(&sh_coro_trampoline_posix);
        co->coro_ctx.sp       = static_cast<int64_t>(top);
#elif defined(__linux__) && defined(__x86_64__)
        top -= 8;
        *reinterpret_cast<uint64_t*>(top) = 0;
        co->coro_ctx.rsp   = static_cast<uint64_t>(top);
        co->coro_ctx.rbp   = 0;
        co->coro_ctx.rip   = reinterpret_cast<uint64_t>(&sh_coro_trampoline_posix);
        co->coro_ctx.mxcsr = 0x1F80u;
        co->coro_ctx.fcw   = 0x037Fu;
#endif
#else
        return 0;
#endif
        const int64_t h = g_sh_coros.alloc(std::move(fresh), sizeof(ShCoroutine), "sh_coro");
        if (h == 0) sh_coro_retire(co);
        return h;
    }

    static int64_t sh_coro_next(int64_t handle) {
        auto keep = g_sh_coros.copy_out(handle);   // lease held across the switch
        ShCoroutine* co = keep ? keep->get() : nullptr;
        if (!co || !co->in_use) return 0;
        if (co->done) return co->yield_value;
        if (co->running) return 0;
        co->caller = g_sh_current_coro;
        g_sh_current_coro = co;
        co->running = true;
#if defined(_WIN32)
        co->caller_fiber = GetCurrentFiber();
        SwitchToFiber(co->fiber);
#elif defined(EMBER_SH_CORO_POSIX_CTX)
        ember_ctx_switch(&co->caller_ctx, &co->coro_ctx);
#endif
        co->running = false;
        g_sh_current_coro = co->caller;
        if (co->done) sh_coro_retire(co);
        return co->yield_value;
    }

    static int64_t sh_coro_done(int64_t handle) {
        auto keep = g_sh_coros.copy_out(handle);
        ShCoroutine* co = keep ? keep->get() : nullptr;
        if (!co || !co->in_use) return 1;
        return co->done ? 1 : 0;
    }

    static int64_t sh_coro_yield(int64_t value) {
        ShCoroutine* co = g_sh_current_coro;
        if (!co) return 0;
        co->yield_value = value;
        co->running = false;
        g_sh_current_coro = co->caller;
#if defined(_WIN32)
        SwitchToFiber(co->caller_fiber);
#elif defined(EMBER_SH_CORO_POSIX_CTX)
        ember_ctx_switch(&co->coro_ctx, &co->caller_ctx);
#endif
        return 0;
    }
}

static const std::unordered_map<std::string, void*>& audited_native_symbols() {
    static const std::unordered_map<std::string, void*> table = []() {
        std::unordered_map<std::string, void*> m;
        // Audited math helpers
        m["abs_i64"]   = (void*)&sh_abs_i64;
        m["min_i64"]   = (void*)&sh_min_i64;
        m["max_i64"]   = (void*)&sh_max_i64;
        m["clamp_i64"] = (void*)&sh_clamp_i64;
        m["sqrt_f64"]  = (void*)&sh_sqrt_f64;
        m["sin_f64"]   = (void*)&sh_sin_f64;
        m["cos_f64"]   = (void*)&sh_cos_f64;
        m["pow_f64"]   = (void*)&sh_pow_f64;
        m["floor_f64"] = (void*)&sh_floor_f64;
        m["ceil_f64"]  = (void*)&sh_ceil_f64;
        m["abs_f64"]   = (void*)&sh_abs_f64;

        // Audited self-hosted cooperative coroutine helpers
        m["sh_coro_start"] = (void*)&sh_coro_start;
        m["sh_coro_next"]  = (void*)&sh_coro_next;
        m["sh_coro_done"]  = (void*)&sh_coro_done;
        m["sh_coro_yield"] = (void*)&sh_coro_yield;

        // Audited ext_array helpers (sharing the live host ext_array store)
        std::unordered_map<std::string, NativeSig> arr_sigs;
        ext_array::register_natives(arr_sigs);
        static const char* kAllowedArray[] = {
            "array_new", "array_length", "array_resize",
            "array_push_i64", "array_get_i64", "array_set_i64",
            "array_push_u8", "array_get_u8", "array_set_u8",
            "array_pop_i64", "array_pop_u8", "array_clear"
        };
        for (const char* name : kAllowedArray) {
            auto it = arr_sigs.find(name);
            if (it != arr_sigs.end() && it->second.fn_ptr) {
                m[name] = it->second.fn_ptr;
            }
        }
        return m;
    }();
    return table;
}

// native_symbol_addr(name: string) -> i64
// Looks up an explicit, audited static table of C-ABI runtime helpers and
// returns the function pointer as an i64 (0 if unknown or invalid handle).
static int64_t n_native_symbol_addr(int64_t name_handle) {
    const std::optional<std::string> name_copy = ext_string::copy(name_handle);
    const std::string* name = name_copy ? &*name_copy : nullptr;
    if (!name || name->empty()) return 0;
    const auto& tbl = audited_native_symbols();
    auto it = tbl.find(*name);
    if (it == tbl.end()) return 0;
    return reinterpret_cast<int64_t>(it->second);
}

// Register the natives, all PERM_NATIVE_CODE-gated (raw execution is a
// security surface — a script that can mint + call executable pages can branch
// to arbitrary host code). Mirrors ext_io/ext_array's BindingBuilder shape.
void register_natives(std::unordered_map<std::string, NativeSig>& m) {
    BindingBuilder b;
    const auto Str = bind_handle("string");
    // GA-SAFE-04: all ext_call_raw natives require PERM_NATIVE_CODE
    // (PERM_FFI is the all-bits alias so --ffi continues to grant them).
    b.add("call_raw",            type_i64(), {type_i64(), type_i64()},
          (void*)&n_call_raw,            PERM_NATIVE_CODE);
    b.add("make_executable",     type_i64(), {type_i64()},
          (void*)&n_make_executable,     PERM_NATIVE_CODE);
    b.add("free_executable_ptr", type_void(), {type_i64()},
          (void*)&n_free_executable_ptr, PERM_NATIVE_CODE);
    b.add("native_target_arch",  type_i64(), {},
          (void*)&n_native_target_arch,  PERM_NATIVE_CODE);
    b.add("array_data_ptr",      type_i64(), {type_i64()},
          (void*)&n_array_data_ptr,      PERM_NATIVE_CODE);
    b.add("native_symbol_addr",  type_i64(), {Str},
          (void*)&n_native_symbol_addr,  PERM_NATIVE_CODE);
    NativeTable t = b.build();
    for (auto& kv : t.natives) m[kv.first] = std::move(kv.second);
}

// Stateless extension: no host slot vector to clear. The executable pages
// minted by make_executable are owned by the caller (freed via
// free_executable_ptr), not tracked here, so reset() has nothing to free.
// Provided for API symmetry with the other extensions (a host that resets all
// stores on unload calls it uniformly).
void reset() {
    sh_coro_cleanup_all();
}

} // namespace ember::ext_call_raw
