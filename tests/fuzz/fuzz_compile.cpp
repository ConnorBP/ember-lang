// fuzz_compile.cpp - libFuzzer harness for the whole compiler, no execution
// (TC90/F106).
//
// fuzz_lexer stops at the parser and fuzz_em_loader starts from bytes, so the
// largest script-reachable surface - sema, the host globals layout, lowering
// and the backend emitter - had no fuzz harness. This one feeds arbitrary
// bytes as source through lex -> parse -> sema (string/array/math natives,
// qualified host slots) -> compute_host_globals_layout / register_host_globals
// -> compile_func for every function, configured as the hosts compile (context
// register, safe_defaults guards, trap stub, fn-reference allowlist). Nothing is finalized or called: CompiledFn::bytes is only
// produced, never mapped executable. Every input must end in a clean
// diagnostic (lex/parse/sema error, a refused layout, an empty compile, or a
// std::exception such as safety::DepthLimitExceeded) - never a crash.
//
// The compile runs on a SMALL-stack thread (512 KiB, x4 under ASan whose
// frames are larger): hosts compile on worker threads and the WASM build runs
// the frontend on V8's native stack, so a recursion bound that only holds on
// an 8 MiB main stack is a crash here (the frontend_robustness_test shape).
//
// Build (Linux/CI with libFuzzer): ENABLE_FUZZERS=ON builds `fuzz_compile`.
//   ./fuzz_compile -max_total_time=60 <seed dir: tests/lang/*.ember>
// fuzz_batch_driver links this file with EMBER_FUZZ_NO_LIBFUZZER_ENTRY and
// calls ember_fuzz_compile_one on every corpus file (ctest fuzz_batch).
#include "fuzz_harnesses.hpp"

#include "../src/ast.hpp"
#include "../src/codegen.hpp"
#include "../src/dispatch_table.hpp"
#include "../src/lexer.hpp"
#include "../src/lifecycle.hpp"   // assign_script_slots, compute_host_globals_layout, register_host_globals
#include "../src/parser.hpp"
#include "../src/safety.hpp"
#include "../src/sema.hpp"
#include "ext_array.hpp"
#include "ext_math.hpp"
#include "ext_string.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#if defined(_WIN32)
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#else
#  include <pthread.h>
#endif

#if defined(__SANITIZE_ADDRESS__)
#  define EMBER_FUZZ_ASAN 1
#elif defined(__has_feature)
#  if __has_feature(address_sanitizer)
#    define EMBER_FUZZ_ASAN 1
#  endif
#endif

namespace {

#if defined(EMBER_FUZZ_ASAN)
constexpr size_t kDefaultCompileStackBytes = 4 * 512 * 1024;
#else
constexpr size_t kDefaultCompileStackBytes = 512 * 1024;
#endif

// EMBER_FUZZ_COMPILE_STACK_KB=<n> overrides the thread stack (64 KiB..64 MiB),
// e.g. to bisect how much stack an input needs or to replay with a host's
// real worker-stack size.
size_t compile_stack_bytes() {
    static const size_t bytes = [] {
        const char* e = std::getenv("EMBER_FUZZ_COMPILE_STACK_KB");
        if (!e || !*e) return kDefaultCompileStackBytes;
        const unsigned long long kb = std::strtoull(e, nullptr, 10);
        if (kb < 64 || kb > 64ull * 1024) return kDefaultCompileStackBytes;
        return size_t(kb) * 1024;
    }();
    return bytes;
}

struct Job {
    const uint8_t* data;
    size_t size;
};

std::atomic<long> g_fns_emitted{0};

// A non-null trap stub, as every host sets (ember_cli_trap): with it the
// emitters produce the guard paths hosts compile (budget / depth / bounds /
// call-target traps). Nothing is ever executed, so it is never called.
void fuzz_compile_trap_stub_never_called() {}

// Full compile, no execution. Every failure mode short of a crash is a clean
// rejection, so the return value is not interesting to the fuzzer.
void compile_no_exec(const Job& job) {
    using namespace ember;
    std::string src(reinterpret_cast<const char*>(job.data), job.size);
    auto lr = tokenize(src, "<fuzz>");
    if (!lr.ok) return;
    try {
        auto pr = parse(std::move(lr.toks));
        if (!pr.ok) return;
        Program prog = std::move(pr.program);

        // Qualified keys (`Ns::f` / `f` never share one) exactly as every
        // host builds them (RV26/TC51): bare-name keys made sema reject every
        // namespaced program, so namespaced code never reached the emitter.
        std::unordered_map<std::string, int> slots = assign_script_slots(prog);

        std::unordered_map<std::string, NativeSig> natives;
        ext_string::register_natives(natives);
        ext_array::register_natives(natives);
        ext_math::register_natives(natives);
        OpOverloadTable overloads;
        ext_string::register_overloads(overloads);

        StructLayoutTable layouts = build_struct_layouts(prog);
        prog.string_xor_key = 0;
        auto sr = sema(prog, natives, slots, 0, &overloads, &layouts);
        if (!sr.ok) return;

        // The host globals layout (K6): sized from the declared globals, keyed
        // by bare and `Ns::` names. A refused layout is a clean rejection.
        HostGlobalsLayout tgl;
        std::string lerr;
        if (!compute_host_globals_layout(prog, layouts, tgl, &lerr)) return;
        GlobalsBlock gb;
        if (!register_host_globals(prog, tgl, gb, &lerr)) return;
        std::vector<uint8_t> gb_store(size_t(tgl.total_size), 0);
        gb.base = int64_t(reinterpret_cast<uintptr_t>(gb_store.data()));

        DispatchTable table(prog.funcs.size());
        CodeGenCtx ctx;
        ctx.globals_base = gb.base;
        ctx.globals_index = &gb.index;
        ctx.globals_types = &gb.types;
        ctx.globals_offsets = &gb.offsets;
        ctx.dispatch_base = int64_t(table.base());
        ctx.natives = &natives;
        ctx.script_slots = &slots;
        ctx.structs = &layouts;
        // The host configuration (ember_cli's run path, RV25): the context
        // register (without it every function with try/catch/throw fails to
        // compile, so try lowering was never fuzzed), safe_defaults (budget +
        // depth guards), a trap stub and the fn-reference allowlist (the
        // call-target guards), all baked by address into bytes that are never
        // run.
        ctx.trap_stub = reinterpret_cast<void*>(&fuzz_compile_trap_stub_never_called);
        ctx.use_context_reg = true;
        ctx.safe_defaults();
        std::vector<uint8_t> fn_allowlist = build_fn_allowlist(slots, int(slots.size()));
        ctx.fn_allowlist_base = int64_t(reinterpret_cast<uintptr_t>(fn_allowlist.data()));
        ctx.fn_slot_count = int64_t(slots.size());
        for (auto& fn : prog.funcs) {
            CompiledFn cf = compile_func(fn, ctx);
            // bytes only: never finalized, never executed
            if (!cf.bytes.empty()) g_fns_emitted.fetch_add(1, std::memory_order_relaxed);
        }
    } catch (const std::exception&) {
        // DepthLimitExceeded and every other diagnostic exception: clean.
    }
}

#if defined(_WIN32)
DWORD WINAPI compile_thread(LPVOID p) {
    compile_no_exec(*static_cast<const Job*>(p));
    return 0;
}
#else
void* compile_thread(void* p) {
    compile_no_exec(*static_cast<const Job*>(p));
    return nullptr;
}
#endif

// Run the compile on a fresh small-stack thread. If the thread cannot be
// created (resource limits), compile on the caller's stack instead: the
// input is still exercised, only the stack bound is weaker.
void run_on_small_stack(const Job& job) {
#if defined(_WIN32)
    HANDLE h = CreateThread(nullptr, compile_stack_bytes(), compile_thread,
                            const_cast<Job*>(&job), STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
    if (!h) { compile_no_exec(job); return; }
    WaitForSingleObject(h, INFINITE);
    CloseHandle(h);
#else
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, compile_stack_bytes());
    pthread_t th;
    if (pthread_create(&th, &attr, compile_thread, const_cast<Job*>(&job)) != 0) {
        pthread_attr_destroy(&attr);
        compile_no_exec(job);
        return;
    }
    pthread_join(th, nullptr);
    pthread_attr_destroy(&attr);
#endif
}

}  // namespace

long ember_fuzz_compile_fns_emitted() {
    return g_fns_emitted.load(std::memory_order_relaxed);
}

int ember_fuzz_compile_one(const uint8_t* data, size_t size) {
    // Source larger than 1 MiB only slows the fuzzer down (the lexer caps
    // strings, not files); real scripts are far smaller.
    if (size > (1u << 20)) return 0;
    run_on_small_stack(Job{data, size});
    return 0;
}

#ifndef EMBER_FUZZ_NO_LIBFUZZER_ENTRY
extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    return ember_fuzz_compile_one(data, size);
}
#endif
