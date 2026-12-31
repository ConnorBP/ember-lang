// conc_fix_regression_test.cpp — regressions for the threads / coroutines / GC
// fix round (group `conc`).
//
//   [A] GcHeap core: callback/observer (un)registration during dispatch is
//       tombstoned (F189), user pointers keep malloc alignment (F158), size
//       cap before any arithmetic (F80), abort_sweep fail-safe, empty-heap
//       collect does no work (F81).
//   [B] ext_gc: an UNATTACHED thread's JIT allocations are pinned and never
//       swept (F37/F45/F49); geometric auto-collect (F81); a corrupted /
//       self-linked shadow-stack chain aborts the sweep instead of hanging or
//       freeing (F46 defence in depth).
//   [C] HotReloadDomain external pins: a page retired after a pin was taken
//       is not reclaimed until the pin is released (F68).
//   [D] Wiring: a coroutine / legacy worker holds an external pin for its
//       lifetime (F68); coroutine natives refuse every thread but the owner
//       without blocking (F93/F96).
//   [E] --gc-env script regressions run through ember_cli (argv[1]): the
//       lang runner never passes --gc-env, so these shadow-stack / worker-heap
//       cases (F35/F36/F37/F44/F45/F46/F49/F59/F60/F62) are only covered here,
//       including the repair-pass non-LIFO join hand-off and blocked-joiner
//       rooting cases (R1/R2). Every child runs under its own deadline and
//       the phase is capped, so a hang fails that case instead of the whole
//       binary hitting the ctest TIMEOUT (RC19; E0 self-checks the deadline).
//   [F] keyed worker budget pool reserve/refund (R6).
//   [G] thread_init_keyed refuses an instance without a usable dispatch
//       record and publishes no keyed state when it does (TC62).
//
// Usage: conc_fix_regression_test [path/to/ember_cli]   ([E] skipped without it)

#include "../src/gc.hpp"
#include "../src/gc_roots.hpp"
#include "../src/context.hpp"
#include "../src/dispatch_table.hpp"
#include "../src/hot_reload_domain.hpp"
#include "../src/jit_memory.hpp"
#include "../src/key_provider.hpp"
#include "../src/module_instance.hpp"
#include "../src/runtime_extension_state.hpp"
#include "../extensions/gc/ext_gc.hpp"
#include "../extensions/coroutine/ext_coroutine.hpp"
#include "../extensions/thread/ext_thread.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>
#if !defined(_WIN32)
#include <cerrno>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

// Wall-clock bounds are for native runs; under a cross-compiling emulator
// CMake sets EMBER_TEST_TIME_SCALE (end of CMakeLists.txt). Native runs use 1.
static double test_time_scale() {
    const char* s = std::getenv("EMBER_TEST_TIME_SCALE");
    double v = s ? std::atof(s) : 1.0;
    return v >= 1.0 ? v : 1.0;
}
extern char** environ;
#endif

using namespace ember;
using namespace ember::gc;

static int g_fail = 0;
static void ck(bool c, const char* m) {
    std::printf("[%s] %s\n", c ? "PASS" : "FAIL", m);
    if (!c) g_fail = 1;
}

// ─── [A] GcHeap core ───────────────────────────────────────────────────────
struct CbState {
    GcHeap* heap = nullptr;
    GcTraceToken victim = 0;   // token A unregisters
    int calls_a = 0, calls_b = 0, calls_c = 0;
    void* root = nullptr;
};

static void part_a() {
    std::printf("=== [A] GcHeap core ===\n");
    // A1: callback A unregisters a LATER callback B mid-collect: B must not be
    // invoked (its user data may already be gone); C after it still runs.
    {
        GcHeap h;
        void* obj = h.alloc(8, refmap_none());
        CbState st; st.heap = &h; st.root = obj;
        h.register_trace_callback(&st, [](void* ud, GcTraceVisitor& v) {
            auto* s = static_cast<CbState*>(ud);
            ++s->calls_a;
            s->heap->unregister_trace_callback(s->victim);
            v.report(s->root);
        });
        st.victim = h.register_trace_callback(&st, [](void* ud, GcTraceVisitor&) {
            ++static_cast<CbState*>(ud)->calls_b;
        });
        h.register_trace_callback(&st, [](void* ud, GcTraceVisitor&) {
            ++static_cast<CbState*>(ud)->calls_c;
        });
        h.collect();
        ck(st.calls_a == 1 && st.calls_b == 0 && st.calls_c == 1,
           "A1 F189: callback unregistered mid-collect is never invoked; later ones still are");
        ck(h.is_live(obj), "A1 F189: reported root survives");
        h.collect();
        ck(st.calls_a == 2 && st.calls_b == 0 && st.calls_c == 2,
           "A1 F189: tombstone compacted; next cycle unchanged");
    }
    // A2: an observer that unregisters ITSELF must not make the next observer
    // be skipped for this barrier; an observer added mid-barrier is not run.
    {
        GcHeap h;
        void* o = h.alloc(16, refmap_none());
        void* c = h.alloc(16, refmap_none());
        struct Obs { GcHeap* h; GcBarrierToken self = 0; int a = 0, b = 0, late = 0; } st{&h};
        st.self = h.register_barrier_observer(&st, [](void* ud, void*, void*) {
            auto* s = static_cast<Obs*>(ud);
            ++s->a;
            s->h->unregister_barrier_observer(s->self);
            s->h->register_barrier_observer(s, [](void* u2, void*, void*) {
                ++static_cast<Obs*>(u2)->late;
            });
        });
        h.register_barrier_observer(&st, [](void* ud, void*, void*) {
            ++static_cast<Obs*>(ud)->b;
        });
        h.write_barrier(o, c);
        ck(st.a == 1 && st.b == 1 && st.late == 0,
           "A2 F189: self-unregistering observer does not skip the next; mid-barrier add not run");
        h.write_barrier(o, c);
        ck(st.a == 1 && st.b == 2 && st.late == 1,
           "A2 F189: removed observer gone, added observer runs on the next barrier");
    }
    // A3: alignment (F158).
    {
        GcHeap h;
        bool ok = true;
        const size_t want = alignof(std::max_align_t) >= 16 ? 16 : 8;
        for (int rc = 0; rc < 4; ++rc) {
            RefMap rm;
            for (int i = 0; i < rc; ++i) rm.ptr_byte_offsets.push_back(uint32_t(i * 8));
            for (size_t sz : {size_t(1), size_t(8), size_t(24), size_t(40)}) {
                void* p = h.alloc(sz + size_t(rc) * 8, rm);
                if (!p || (reinterpret_cast<uintptr_t>(p) % want) != 0) ok = false;
            }
        }
        ck(ok, "A3 F158: every user pointer is malloc-aligned (16 on 64-bit hosts)");
        h.collect();
        ck(h.stats().live_objects == 0, "A3: padded headers still recovered + freed by sweep");
    }
    // A4: size cap (F80) — refused before any arithmetic.
    {
        GcHeap h;
        ck(h.alloc(kMaxGcObjectBytes + 1, refmap_none()) == nullptr, "A4 F80: size > cap refused");
        ck(h.alloc(SIZE_MAX, refmap_none()) == nullptr, "A4 F80: SIZE_MAX refused (no wrap)");
        ck(h.alloc(SIZE_MAX - 8, refmap_none()) == nullptr, "A4 F80: near-SIZE_MAX refused");
        ck(h.stats().live_objects == 0, "A4: nothing allocated");
    }
    // A5: abort_sweep fail-safe.
    {
        GcHeap h;
        void* obj = h.alloc(8, refmap_none());   // unrooted
        h.register_trace_callback(nullptr, [](void*, GcTraceVisitor& v) { v.abort_sweep(); });
        h.collect();
        ck(h.is_live(obj) && h.stats().aborted_sweeps == 1,
           "A5: a callback that aborts the sweep keeps every object (fail-safe)");
    }
    // A6: empty heap: collect does not run callbacks (F81: no unmetered scans).
    {
        GcHeap h;
        int calls = 0;
        h.register_trace_callback(&calls, [](void* ud, GcTraceVisitor&) { ++*static_cast<int*>(ud); });
        h.collect();
        ck(calls == 0 && h.stats().collections == 1, "A6 F81: empty-heap collect skips root providers");
    }
    // A7 (R5): root registration is O(1). 200k slots added then removed in
    // insertion order (the old backward linear scan + vector erase made this
    // ~2e10 steps); duplicate registration still needs one remove each.
    {
        GcHeap h;
        const size_t n = 200000;
        std::vector<void*> slots(n, nullptr);
        auto t0 = std::chrono::steady_clock::now();
        for (size_t i = 0; i < n; ++i) h.add_root(&slots[i]);
        for (size_t i = 0; i < n; ++i) h.remove_root(&slots[i]);
        const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        ck(secs < 5.0 * test_time_scale(), "A7 R5: 200k add_root + remove_root in insertion order is fast (O(1) each)");
        void* obj = h.alloc(8, refmap_none());
        void* slot = obj;
        h.add_root(&slot); h.add_root(&slot);
        h.remove_root(&slot);
        h.collect();
        const bool kept = h.is_live(obj);
        h.remove_root(&slot);
        h.collect();
        ck(kept && !h.is_live(obj), "A7: a twice-added root needs two removes");
    }
}

// ─── [B] ext_gc ────────────────────────────────────────────────────────────
using NativeI64 = int64_t (*)(int64_t);
using Native0   = int64_t (*)();

static std::unordered_map<std::string, NativeSig> gc_natives() {
    std::unordered_map<std::string, NativeSig> m;
    ext_gc::register_natives(m);
    return m;
}

static void part_b() {
    std::printf("=== [B] ext_gc ===\n");
    auto m = gc_natives();
    auto alloc_env = reinterpret_cast<NativeI64>(m.at("__ember_gc_alloc_env").fn_ptr);
    auto collect   = reinterpret_cast<Native0>(m.at("__ember_gc_collect").fn_ptr);
    auto gc_new    = reinterpret_cast<NativeI64>(m.at("gc_new").fn_ptr);

    // B1: unattached thread (a thread_spawn worker / --tick thread / bench):
    // a JIT env alloc is pinned, so neither an explicit collect nor the
    // threshold auto-collect frees it while its frame still holds it.
    {
        bool live_after = false, live_after_auto = false;
        int64_t freed = -1;
        std::thread t([&] {
            ext_gc::gc_init();
            int64_t env = alloc_env(16);
            freed = collect();
            live_after = ext_gc::gc_is_live(env);
            for (int i = 0; i < 3000; ++i) (void)alloc_env(16);   // crosses the 1024 threshold
            live_after_auto = ext_gc::gc_is_live(env);
        });
        t.join();
        ck(freed == 0 && live_after, "B1 F37/F45/F49: unattached-thread env survives an explicit collect");
        ck(live_after_auto, "B1 F37/F45/F49: unattached-thread env survives auto-collects");
    }
    // B2: geometric threshold (F81): 20000 pinned gc_new run few collections.
    {
        int collections = 0;
        double secs = 0;
        std::thread t([&] {
            ext_gc::gc_init();
            ext_gc::gc_reset();
            ext_gc::gc_register_trace_callback(&collections, [](void* ud, GcTraceVisitor&) {
                ++*static_cast<int*>(ud);
            });
            auto t0 = std::chrono::steady_clock::now();
            for (int i = 0; i < 20000; ++i) (void)gc_new(8);
            secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            ext_gc::gc_reset();
        });
        t.join();
        ck(collections > 0 && collections < 32,
           "B2 F81: auto-collect is geometric (O(log N) collections for N pinned objects)");
        std::printf("      (20000 gc_new: %d collections, %.3fs)\n", collections, secs);
    }
    // B3: huge script sizes are refused before the size_t conversion.
    {
        ck(gc_new(int64_t(4294967280LL)) == 0 && gc_new(int64_t(4294967312LL)) == 0 &&
           gc_new(int64_t(kMaxGcObjectBytes) + 1) == 0,
           "B3 F80: gc_new of > 1 GiB / 2^32-wrapping sizes returns 0");
    }
    // B4: a self-linked shadow-stack record (the F46 dangling-head shape)
    // aborts the sweep instead of hanging or freeing.
    {
        bool done = false, live = false;
        std::thread t([&] {
            ext_gc::gc_init();
            ext_gc::gc_reset();
            context_t ctx;
            GcFrameRecord rec{nullptr, nullptr, nullptr};
            rec.prev = &rec;
            ctx.gc_frame_head = &rec;
            ext_gc::gc_attach_context(&ctx, nullptr);
            int64_t env = ext_gc::gc_alloc_env(16);   // unpinned, unrooted
            ext_gc::gc_collect();
            live = ext_gc::gc_is_live(env);
            ext_gc::gc_detach_context(&ctx);
            ext_gc::gc_reset();
            done = true;
        });
        t.join();
        ck(done && live, "B4 F46: self-linked chain -> sweep aborted (terminates, frees nothing)");
    }
    // B5: parked chains are walked: an env only referenced from a parked
    // (suspended-coroutine) chain survives a collect.
    {
        bool live = false, freed_after = false;
        std::thread t([&] {
            ext_gc::gc_init();
            ext_gc::gc_reset();
            context_t ctx;
            ext_gc::gc_attach_context(&ctx, nullptr);
            int64_t env = ext_gc::gc_alloc_env(16);
            // A fake frame: one slot at frame_base - 8 holding env.
            alignas(16) int64_t frame[4] = {0, 0, 0, env};
            GcFrameMap map; map.offs.push_back(-8);
            GcFrameRecord rec{nullptr, &frame[4], &map};
            GcParkedChain node; node.head = &rec;
            GcParkedChain* list = &node;
            ctx.gc_parked_chains = &list;
            ext_gc::gc_collect();
            live = ext_gc::gc_is_live(env);
            list = nullptr;   // unpark
            ext_gc::gc_collect();
            freed_after = !ext_gc::gc_is_live(env);
            ext_gc::gc_detach_context(&ctx);
            ext_gc::gc_reset();
        });
        t.join();
        ck(live, "B5 F60/F62: env held only by a parked chain survives a collect");
        ck(freed_after, "B5: once unparked (and unreferenced) it is collected");
    }
    // B6 (R2): a BLOCKED JOINER's chain (ctx->gc_blocked_joiners) is walked.
    {
        bool live = false, freed_after = false;
        std::thread t([&] {
            ext_gc::gc_init();
            ext_gc::gc_reset();
            context_t ctx;
            ext_gc::gc_attach_context(&ctx, nullptr);
            int64_t env = ext_gc::gc_alloc_env(16);
            alignas(16) int64_t frame[4] = {0, 0, 0, env};
            GcFrameMap map; map.offs.push_back(-8);
            GcFrameRecord rec{nullptr, &frame[4], &map};
            GcParkedChain node; node.head = &rec;
            ctx.gc_blocked_joiners = &node;
            ext_gc::gc_collect();
            live = ext_gc::gc_is_live(env);
            ctx.gc_blocked_joiners = nullptr;
            ext_gc::gc_collect();
            freed_after = !ext_gc::gc_is_live(env);
            ext_gc::gc_detach_context(&ctx);
            ext_gc::gc_reset();
        });
        t.join();
        ck(live, "B6 R2: env held only by a blocked joiner's chain survives a collect");
        ck(freed_after, "B6: once the joiner is unlinked (and unreferenced) it is collected");
    }
    // B7 (R5): worker attach. The host attaches ctx on THIS thread; a worker
    // thread running script on ctx (tls_worker_context) collects its own heap
    // precisely through ctx: a frame-held env survives, a dead env is freed;
    // after the host detaches, the worker's collect aborts (frees nothing).
    {
        context_t ctx;
        ext_gc::gc_init();
        ext_gc::gc_attach_context(&ctx, nullptr);
        std::atomic<int> phase{0};
        bool kept = false, freed_dead = false, kept_after_detach = false, unpinned = false;
        std::thread w([&] {
            ember::tls_worker_context = &ctx;
            int64_t held = alloc_env(16);
            int64_t dead = alloc_env(16);
            unpinned = !ext_gc::gc_unroot_env(held);   // precise: never pinned
            alignas(16) int64_t frame[4] = {0, 0, 0, held};
            GcFrameMap map; map.offs.push_back(-8);
            GcFrameRecord rec{nullptr, &frame[4], &map};
            ctx.gc_frame_head = &rec;
            collect();
            kept = ext_gc::gc_is_live(held);
            freed_dead = !ext_gc::gc_is_live(dead);
            phase.store(1);
            while (phase.load() != 2) std::this_thread::yield();
            ctx.gc_frame_head = nullptr;   // roots gone, but host detached
            collect();
            kept_after_detach = ext_gc::gc_is_live(held);
            ember::tls_worker_context = nullptr;
        });
        while (phase.load() != 1) std::this_thread::yield();
        ext_gc::gc_detach_context(&ctx);
        phase.store(2);
        w.join();
        ext_gc::gc_reset();
        ck(unpinned && kept && freed_dead,
           "B7 R5: worker on a host-attached context collects precisely (live kept, dead freed)");
        ck(kept_after_detach, "B7 R5: after the host detaches, a worker collect frees nothing (fail-safe)");
    }
    // B8 (R5): a worker on a context NO host attached (--tick, bench, keyed)
    // keeps the pin fail-safe.
    {
        context_t ctx;
        bool live = false;
        std::thread w([&] {
            ember::tls_worker_context = &ctx;
            int64_t env = alloc_env(16);
            collect();
            live = ext_gc::gc_is_live(env);
            ember::tls_worker_context = nullptr;
        });
        w.join();
        ck(live, "B8 R5: worker on an unattached context still pins its envs");
    }
    // B9 (R5): teardown of 200k pins is O(N) (was O(N^2) remove_root scans).
    {
        double secs = 0;
        std::thread t([&] {
            ext_gc::gc_init();
            ext_gc::gc_reset();
            for (int i = 0; i < 200000; ++i) (void)gc_new(8);
            auto t0 = std::chrono::steady_clock::now();
            ext_gc::gc_reset();
            secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        });
        t.join();
        ck(secs < 5.0 * test_time_scale(), "B9 R5: gc_reset with 200k pins is fast (O(N))");
        std::printf("      (gc_reset of 200k pins: %.3fs)\n", secs);
    }
}

// ─── [C] HotReloadDomain external pins ─────────────────────────────────────
static void* make_page() {
    // Never executed; reclaim() frees it with free_executable.
    std::vector<uint8_t> code(16, 0);
    return alloc_executable(code);
}

static void part_c() {
    std::printf("=== [C] HotReloadDomain external pins (F68) ===\n");
    auto& pins = HotReloadExternalPins::instance();
    const size_t base_pins = pins.active_count();
    {
        DispatchTable t(1);
        HotReloadDomain d;
        void* x = make_page();
        void* y = make_page();
        t.set(0, x);
        const uint64_t tok = hot_reload_external_pin();   // e.g. a suspended coroutine
        auto pub = d.publish(t, 0, y);
        ck(pub.ok && pub.old_page_retired, "C1: publish retires the old page");
        ck(d.reclaim() == 0 && d.retired_page_count() == 1,
           "C1 F68: page retired after an external pin is NOT reclaimed while pinned");
        hot_reload_external_unpin(tok);
        ck(d.reclaim() == 1 && d.retired_page_count() == 0,
           "C1 F68: reclaimed once the pin is released");
        // C2: a pin taken AFTER the publication does not pin the old page.
        void* z = make_page();
        auto pub2 = d.publish(t, 0, z);
        const uint64_t tok2 = hot_reload_external_pin();
        ck(pub2.ok && d.reclaim() == 1, "C2 F68: pin taken after publication does not block reclaim");
        hot_reload_external_unpin(tok2);
        free_executable(t.get(0));
    }
    ck(pins.active_count() == base_pins, "C: pin registry balanced");
}

// ─── [D] extension wiring ──────────────────────────────────────────────────
static NativeI64 g_yield = nullptr;
static std::atomic<int64_t> g_pins_seen_in_worker{-1};

extern "C" int64_t conc_test_coro_body(int64_t /*a*/) {
    g_yield(1);
    return 2;
}
extern "C" int64_t conc_test_worker_body(int64_t /*a*/) {
    g_pins_seen_in_worker.store(int64_t(HotReloadExternalPins::instance().active_count()));
    return 5;
}

static void part_d() {
    std::printf("=== [D] coroutine / thread wiring (F68, F93/F96) ===\n");
    auto& pins = HotReloadExternalPins::instance();
    const size_t base_pins = pins.active_count();
    std::vector<std::atomic<void*>> table(2);
    table[0].store(reinterpret_cast<void*>(&conc_test_coro_body));
    table[1].store(reinterpret_cast<void*>(&conc_test_worker_body));
    static context_t ctx;
    ctx.budget_remaining = INT64_MAX;

    std::unordered_map<std::string, NativeSig> cm;
    ext_coroutine::register_natives(cm);
    using Native2 = int64_t (*)(int64_t, int64_t);
    auto start = reinterpret_cast<Native2>(cm.at("coroutine_start").fn_ptr);
    auto next  = reinterpret_cast<NativeI64>(cm.at("coroutine_next").fn_ptr);
    auto done  = reinterpret_cast<NativeI64>(cm.at("coroutine_done").fn_ptr);
    g_yield    = reinterpret_cast<NativeI64>(cm.at("__ember_coro_yield").fn_ptr);
    if (ext_coroutine::coroutine_init(&ctx, table.data(), 2)) {
        int64_t h = start(0, 0);
        ck(h != 0 && pins.active_count() == base_pins + 1, "D1 F68: a started coroutine holds an external pin");
        int64_t v1 = next(h);
        ck(v1 == 1 && pins.active_count() == base_pins + 1, "D1 F68: a suspended coroutine keeps its pin");
        // F93/F96: another thread is refused immediately (no block, no migration).
        int64_t other_next = -1, other_done = -1, other_start = -1;
        std::thread t([&] { other_next = next(h); other_done = done(h); other_start = start(0, 0); });
        t.join();
        ck(other_next == 0 && other_done == 0 && other_start == 0,
           "D1 F93/F96: coroutine natives return 0 on a non-owner thread");
        int64_t v2 = next(h);
        ck(v2 == 2 && done(h) == 1 && pins.active_count() == base_pins,
           "D1 F68: a finished coroutine releases its pin");
        int64_t h2 = start(0, 0);
        ck(h2 != 0 && pins.active_count() == base_pins + 1, "D1: second coroutine pinned");
        ext_coroutine::coroutine_reset();
        ck(pins.active_count() == base_pins, "D1 F68: coroutine_reset releases suspended pins");

        // D3 (the finding's acceptance shape): a SUSPENDED coroutine keeps a
        // page retired by a later reload from being reclaimed; once it
        // finishes the page is reclaimed.
        ext_coroutine::coroutine_init(&ctx, table.data(), 2);
        DispatchTable rt(1);
        HotReloadDomain dom;
        rt.set(0, make_page());
        int64_t h3 = start(0, 0);
        int64_t y1 = next(h3);                       // suspended at its yield
        auto pub = dom.publish(rt, 0, make_page());   // "reload" after start
        size_t freed_while_suspended = dom.reclaim();
        int64_t y2 = next(h3);                       // runs to completion
        size_t freed_after = dom.reclaim();
        ck(y1 == 1 && pub.ok && pub.old_page_retired && freed_while_suspended == 0,
           "D3 F68: reclaim() frees nothing while a coroutine is suspended");
        ck(y2 == 2 && freed_after == 1, "D3 F68: the retired page is reclaimed once the coroutine finished");
        free_executable(rt.get(0));
        ext_coroutine::coroutine_reset();
    } else {
        std::printf("      (coroutines unsupported on this platform: D1 skipped)\n");
    }

    if (ext_thread::thread_init(&ctx, table.data(), 2)) {
        std::unordered_map<std::string, NativeSig> tm;
        ext_thread::register_natives(tm);
        auto spawn = reinterpret_cast<Native2>(tm.at("thread_spawn").fn_ptr);
        auto join  = reinterpret_cast<NativeI64>(tm.at("thread_join").fn_ptr);
        ctx.call_mutex.lock();          // the in-context contract: the caller holds it
        int64_t th = spawn(1, 0);
        int64_t r = join(th);
        ctx.call_mutex.unlock();
        ck(r == 5, "D2: legacy worker ran on the shared context");
        ck(g_pins_seen_in_worker.load() >= int64_t(base_pins) + 1,
           "D2 F68: a legacy worker holds an external pin while it runs");
        ck(pins.active_count() == base_pins, "D2 F68: the pin is released when the worker finishes");

        // D4 B-R7: thread_quiesce() joins unjoined legacy workers without
        // clearing the registered context/dispatch table, so subsequent
        // spawns keep working until thread_reset().
        auto trap_reason = reinterpret_cast<NativeI64>(tm.at("thread_trap_reason").fn_ptr);
        g_pins_seen_in_worker.store(-1);
        int64_t qh = spawn(1, 0);
        ck(qh != 0, "D4 B-R7: spawned unjoined worker for thread_quiesce");
        ext_thread::thread_quiesce();
        ck(g_pins_seen_in_worker.load() >= int64_t(base_pins) + 1,
           "D4 B-R7: thread_quiesce joined the unjoined worker");
        ck(pins.active_count() == base_pins, "D4 B-R7: pin released after thread_quiesce");
        ck(trap_reason(qh) == 0, "D4 B-R7: thread_trap_reason remains valid after thread_quiesce");
        ext_thread::thread_quiesce();  // idempotent no-op

        // Store remains initialized after thread_quiesce(): spawn another
        // unjoined worker and let thread_reset() join it.
        g_pins_seen_in_worker.store(-1);
        int64_t rh = spawn(1, 0);
        ck(rh != 0, "D4 B-R7: store remains usable after thread_quiesce");
        ext_thread::thread_reset();
        ck(g_pins_seen_in_worker.load() >= int64_t(base_pins) + 1,
           "D4 B-R7: thread_reset joined the remaining worker");
        ck(pins.active_count() == base_pins, "D4 B-R7: pin released after thread_reset");
    }
}

// ─── [F] keyed worker budget pool (R6) ────────────────────────────────────
// Keyed workers reserve their budget share atomically at START and refund the
// unused part at finish; N concurrent workers used to each start with the full
// undebited pool. (The keyed thread path itself is x86-64 Win64 only.)
static void part_f() {
    std::printf("=== [F] keyed worker budget pool (R6) ===\n");
    ThreadRuntimeState st;
    st.keyed_worker_budget_pool.store(1000);
    const int n = 8;
    std::vector<int64_t> taken(n, -1);
    std::atomic<int> go{0};
    std::vector<std::thread> ts;
    for (int i = 0; i < n; ++i)
        ts.emplace_back([&, i] {
            while (go.load() == 0) std::this_thread::yield();
            taken[size_t(i)] = st.reserve_worker_budget();
        });
    go.store(1);
    for (auto& t : ts) t.join();
    int64_t sum = 0;
    bool all_positive = true;
    for (int64_t v : taken) { sum += v; if (v <= 0) all_positive = false; }
    ck(sum <= 1000 && sum + st.keyed_worker_budget_pool.load() == 1000,
       "F1 R6: concurrent reservations never exceed the pool (taken + left == pool)");
    ck(all_positive, "F1 R6: every concurrent worker gets a non-zero share while the pool lasts");
    // Each worker consumed half its share; one tries to refund more than it took.
    int64_t consumed = 0;
    for (int i = 0; i < n; ++i) {
        const int64_t t = taken[size_t(i)];
        const int64_t unused = (i == 0) ? t * 10 : t - t / 2;   // i==0: bogus over-refund
        st.refund_worker_budget(t, unused);
        consumed += (i == 0) ? 0 : t / 2;
    }
    ck(st.keyed_worker_budget_pool.load() == 1000 - consumed,
       "F2 R6: refunds return exactly the unused part (clamped to what was reserved)");
    ThreadRuntimeState empty;
    empty.keyed_worker_budget_pool.store(0);
    ck(empty.reserve_worker_budget() == 0, "F3 R6: an exhausted pool reserves nothing");
}

// ─── [G] keyed thread init validates the dispatch record (TC62) ───────────
// thread_init_keyed used to ignore assemble_identity_dispatch_record's result
// and publish keyed state (keyed_mode = true) for an instance with no usable
// record. It now refuses BEFORE publishing anything: a Keyed instance without
// its host-built record, a record whose mode is not the instance's, and (on
// targets without keyed execution, where the identity assembly is a stub) any
// instance whose record cannot be assembled. No JIT code runs here.
extern "C" int64_t conc_test_keyed_entry(int64_t a) { return a; }

static std::shared_ptr<ModuleInstance> make_keyed_test_instance(DispatchTable& tbl,
                                                                 DispatchMode mode) {
    auto inst = std::make_shared<ModuleInstance>();
    inst->module_id = "conc.g";
    inst->mode = mode;
    inst->physical_slot_count = uint32_t(tbl.slots.size());
    inst->logical_slot_count  = uint32_t(tbl.slots.size());
    inst->dispatch_base = int64_t(reinterpret_cast<intptr_t>(tbl.slots.data()));
    inst->entry_table = &tbl;
    inst->named_entries["e"] = 0;
    std::array<uint8_t, 32> mat{};
    mat[0] = 0x5A;
    inst->provider = std::make_shared<FixedMaterialProvider>(mat);
    inst->ext_state = std::make_shared<RuntimeExtensionState>();
    return inst;
}

static void part_g() {
    std::printf("=== [G] keyed thread init validates the dispatch record (TC62) ===\n");
    DispatchTable tbl(1);
    tbl.set(0, reinterpret_cast<void*>(&conc_test_keyed_entry));

    // G1: a Keyed instance with no keyed record (the host never installed one)
    // is refused, and no keyed state is published (pre-fix: true + keyed_mode).
    {
        auto inst = make_keyed_test_instance(tbl, DispatchMode::Keyed);
        const bool ok = ext_thread::thread_init_keyed(*inst);
        ck(!ok, "G1 TC62: thread_init_keyed refuses a Keyed instance without its keyed record");
        ck(!inst->ext_state->thread.keyed_mode && inst->ext_state->thread.instance == nullptr &&
           inst->ext_state->thread.instance_wp.expired(),
           "G1 TC62: a refused init publishes no keyed state (keyed natives stay fail-closed)");
    }
    // G2: a published record whose mode is not the instance's is refused
    // (resolution follows record.mode, which must equal inst.mode).
    {
        auto inst = make_keyed_test_instance(tbl, DispatchMode::Identity);
        inst->record.mode = DispatchMode::Keyed;
        inst->record.physical_slots = tbl.slots.data();
        inst->record.physical_slot_count = 1;
        inst->record.logical_slot_count = 1;
        const bool ok = ext_thread::thread_init_keyed(*inst);
        ck(!ok && !inst->ext_state->thread.keyed_mode,
           "G2 TC62: thread_init_keyed refuses a record whose mode differs from the instance's");
    }
    // G3: an Identity instance with no record yet.
    {
        auto inst = make_keyed_test_instance(tbl, DispatchMode::Identity);
        const bool ok = ext_thread::thread_init_keyed(*inst);
#if defined(__GNUC__) && defined(__x86_64__)
        // Keyed execution target (Win64 / Linux SysV x86-64): the identity
        // record is assembled and published, then the keyed state.
        ck(ok && inst->ext_state->thread.keyed_mode &&
           inst->record.physical_slots == tbl.slots.data() &&
           inst->record.mode == DispatchMode::Identity && inst->record.logical_routes != nullptr,
           "G3 TC62: an Identity instance gets its record assembled and keyed init succeeds");
        // Idempotent: a second init over the same record still succeeds.
        ck(ext_thread::thread_init_keyed(*inst), "G3 TC62: re-init over the assembled record succeeds");
#else
        // No keyed execution on this target (arm64, macOS x86-64, WASM):
        // assemble_identity_dispatch_record is a stub returning false, so init
        // fails closed (pre-fix: true).
        ck(!ok && !inst->ext_state->thread.keyed_mode,
           "G3 TC62: no keyed execution here -> keyed thread init fails closed");
#endif
    }
    // G4 (over-refusal guard, every target): a Keyed instance that carries its
    // host-built keyed record (published physical_slots, matching mode) is
    // accepted and its keyed state published — the validation must not refuse
    // the real keyed path. No assembly and no JIT code are involved.
    {
        auto inst = make_keyed_test_instance(tbl, DispatchMode::Keyed);
        inst->record.mode = DispatchMode::Keyed;
        inst->record.physical_slots = tbl.slots.data();
        inst->record.physical_slot_count = 1;
        inst->record.logical_slot_count = 1;
        const bool ok = ext_thread::thread_init_keyed(*inst);
        const auto& ts = inst->ext_state->thread;
        ck(ok && ts.keyed_mode && ts.instance == inst.get() && !ts.instance_wp.expired(),
           "G4 TC62: a Keyed instance with its keyed record installed is accepted");
    }
}

// ─── [E] --gc-env scripts through ember_cli ───────────────────────────────
struct Script { const char* name; int expect; const char* src; int alt = -1; };

static const Script kScripts[] = {
    {"thr_gc_head", 40,
     "fn w(x: i64) -> i64 { return x; }\n"
     "fn main() -> i64 {\n"
     "  let k: i64 = 40; let f = fn() -> i64 { return k; };\n"
     "  let t: i64 = thread_spawn(&w, 1); let r: i64 = thread_join(t);\n"
     "  let freed: i64 = gc_collect();\n"
     "  let v: i64 = 123; let g = fn() -> i64 { return v; }; let gg: i64 = g();\n"
     "  return f() + freed * 100;\n}\n"},
    {"thr_trap_head", 40,
     "fn w(x: i64) -> i64 {\n"
     "  let a: i64 = 7; let f = fn() -> i64 { return a; };\n"
     "  let mut arr: i64[4]; let i: i64 = x + 10; arr[i] = 1; return f();\n}\n"
     "fn main() -> i64 {\n"
     "  let k: i64 = 40; let f = fn() -> i64 { return k; };\n"
     "  let t: i64 = thread_spawn(&w, 1); let r: i64 = thread_join(t);\n"
     "  let freed: i64 = gc_collect(); return f() + freed * 100;\n}\n"},
    {"thr_byref_after_join", 77,
     "fn w(x: i64) -> i64 { return x; }\n"
     "fn main() -> i64 {\n"
     "  let mut x: i64 = 10; let f = fn[&x](v: i64) -> i64 { x = v; return 0; };\n"
     "  let t: i64 = thread_spawn(&w, 1); let r: i64 = thread_join(t);\n"
     "  let freed: i64 = gc_collect();\n"
     "  let p: i64 = 4096; let g = fn() -> i64 { return p; }; let gg: i64 = g();\n"
     "  let z: i64 = f(77); return x;\n}\n"},
    // R2 (F35/F44/F59 repair): NON-LIFO call_mutex hand-off. Main relocks
    // while worker X is still blocked in its own join; main must reinstate its
    // own GC chain head (else its live env is freed and f() reads 0/123).
    // Looped: each round is a fresh race (pre-fix: ~85% of rounds bad).
    {"thr_nonlifo_gc_loop", 40,
     "fn trivial(x: i64) -> i64 { return x; }\n"
     "fn slow(x: i64) -> i64 { let mut s: i64 = 0; let mut i: i64 = 0;\n"
     "  while (i < 20000) { s = s + i; i = i + 1; } return 1; }\n"
     "fn xjoin(x: i64) -> i64 { let y: i64 = thread_spawn(&slow, 0); return thread_join(y); }\n"
     "fn one_round() -> i64 {\n"
     "  let k: i64 = 40; let f = fn() -> i64 { return k; };\n"
     "  let x: i64 = thread_spawn(&xjoin, 0);\n"
     "  let t: i64 = thread_spawn(&trivial, 1); let r: i64 = thread_join(t);\n"
     "  let freed: i64 = gc_collect();\n"
     "  let v: i64 = 123; let g = fn() -> i64 { return v; }; let gg: i64 = g();\n"
     "  let rx: i64 = thread_join(x); return f(); }\n"
     "fn main() -> i64 { let mut i: i64 = 0; let mut bad: i64 = 0;\n"
     "  while (i < 8) { if (one_round() != 40) { bad = bad + 1; } i = i + 1; }\n"
     "  return 40 + bad; }\n"},
    // R2 second gap: a worker BLOCKED in thread_join holds a main-heap env
    // (loaded from a global) while main runs, drops the global and collects.
    // The blocked joiner's chain must stay rooted (ctx->gc_blocked_joiners).
    // Deterministic: flags force main to collect while X is blocked; slow
    // cannot finish before `go`. Pre-fix: 91 (env freed under X).
    {"thr_blocked_joiner_gc", 41,
     "global g : fn(i64) -> i64 = fn(x: i64) -> i64 { return x; };\n"
     "global ready : i64 = 0;\n"
     "global go : i64 = 0;\n"
     "fn trivial(x: i64) -> i64 { return x; }\n"
     "fn yieldlock() -> i64 { let t: i64 = thread_spawn(&trivial, 0); return thread_join(t); }\n"
     "fn slow(x: i64) -> i64 { while (go == 0) { let z: i64 = yieldlock(); } return 1; }\n"
     "fn setg(k: i64) -> i64 { g = fn(x: i64) -> i64 { return x + k; }; return 0; }\n"
     "fn dropg() -> i64 { g = fn(x: i64) -> i64 { return x; }; return 0; }\n"
     "fn xw(x: i64) -> i64 { let h = g; let y: i64 = thread_spawn(&slow, 0);\n"
     "  ready = 1; let r: i64 = thread_join(y); return h(1); }\n"
     "fn main() -> i64 {\n"
     "  let s0: i64 = setg(40); let x: i64 = thread_spawn(&xw, 0);\n"
     "  while (ready == 0) { let z: i64 = yieldlock(); }\n"
     "  let d: i64 = dropg(); let freed: i64 = gc_collect();\n"
     "  let v: i64 = 1000; let q = fn() -> i64 { return v; }; let qq: i64 = q();\n"
     "  go = 1; let rx: i64 = thread_join(x);\n"
     "  if (rx == 41 && freed == 0) { return 41; } return 90 + freed; }\n"},
    // R5: a worker on a HOST-ATTACHED context roots precisely through the
    // shared context instead of pinning every env, so a closure-heavy worker
    // loop is reclaimed (pre-fix: all 200k envs pinned -> 2, and host
    // teardown was O(N^2) in the pins).
    {"worker_heap_reclaims", 1,
     "fn churn(n: i64) -> i64 { let mut i: i64 = 0; let mut s: i64 = 0;\n"
     "  while (i < n) { let f = fn(x: i64) -> i64 { return x + i; }; s = s + f(1); i = i + 1; }\n"
     "  return gc_live(); }\n"
     "fn main() -> i64 { let t: i64 = thread_spawn(&churn, 200000); let r: i64 = thread_join(t);\n"
     "  if (r >= 0 && r < 50000) { return 1; } return 2; }\n"},
    // R5 soundness: an env on WORKER W1's heap is referenced only from main's
    // frame (loaded from a global main then dropped) while main is blocked in
    // thread_join(W1) and W1 churns + collects its own heap. W1's collector
    // must root main's (blocked-joiner) chain: h(1) == 41, and W1's heap
    // really was collected (live small).
    {"worker_heap_roots_blocked_joiner", 41,
     "global g : fn(i64) -> i64 = fn(x: i64) -> i64 { return x; };\n"
     "global stage : i64 = 0;\n"
     "fn trivial(x: i64) -> i64 { return x; }\n"
     "fn yieldlock() -> i64 { let t: i64 = thread_spawn(&trivial, 0); return thread_join(t); }\n"
     "fn mk(k: i64) -> i64 { g = fn(x: i64) -> i64 { return x + k; }; return 0; }\n"
     "fn dropg() -> i64 { g = fn(x: i64) -> i64 { return x; }; return 0; }\n"
     "fn churn(n: i64) -> i64 { let mut i: i64 = 0; let mut s: i64 = 0;\n"
     "  while (i < n) { let c: i64 = i; let h = fn(x: i64) -> i64 { return x + c; };\n"
     "    s = s + h(0); i = i + 1; } return s; }\n"
     "fn w1(x: i64) -> i64 { let a: i64 = mk(40); stage = 1;\n"
     "  while (stage == 1) { let z: i64 = yieldlock(); }\n"
     "  let s: i64 = churn(5000); let k: i64 = gc_collect();\n"
     "  let v: i64 = 777; let q = fn() -> i64 { return v; }; let qq: i64 = q();\n"
     "  return gc_live(); }\n"
     "fn main() -> i64 { let t: i64 = thread_spawn(&w1, 0);\n"
     "  while (stage == 0) { let z: i64 = yieldlock(); }\n"
     "  let h = g; let d: i64 = dropg(); stage = 2;\n"
     "  let live: i64 = thread_join(t);\n"
     "  if (h(1) != 41) { return 99; } if (live < 0 || live > 1000) { return 77; } return 41; }\n"},
    {"worker_gc", 41,
     "fn w(n: i64) -> i64 {\n"
     "  let a: i64 = 40; let f = fn(x: i64) -> i64 { return x + a; };\n"
     "  let freed: i64 = gc_collect();\n"
     "  let b: i64 = 7; let g = fn(x: i64) -> i64 { return x + b; }; let gg: i64 = g(0);\n"
     "  return freed * 1000 + f(1);\n}\n"
     "fn main() -> i64 { let t: i64 = thread_spawn(&w, 1); return thread_join(t); }\n"},
    {"worker_auto", 41,
     "fn churn(n: i64) -> i64 { let mut i: i64 = 0; let mut s: i64 = 0;\n"
     "  while (i < n) { let c: i64 = i; let h = fn(x: i64) -> i64 { return x + c; };\n"
     "    s = s + h(0); i = i + 1; } return s; }\n"
     "fn w(n: i64) -> i64 { let a: i64 = 40; let f = fn(x: i64) -> i64 { return x + a; };\n"
     "  let s: i64 = churn(3000); return f(1); }\n"
     "fn main() -> i64 { let t: i64 = thread_spawn(&w, 1); return thread_join(t); }\n"},
    {"worker_global", 101,
     "global g : fn(i64) -> i64 = fn(x: i64) -> i64 { return x; };\n"
     "fn w(n: i64) -> i64 { let b: i64 = 100; let f = fn(x: i64) -> i64 { return x + b; };\n"
     "  g = f; return 0; }\n"
     "fn main() -> i64 { let t: i64 = thread_spawn(&w, 1); let r: i64 = thread_join(t);\n"
     "  let k: i64 = gc_collect(); let v: i64 = 7; let q = fn(x: i64) -> i64 { return x + v; };\n"
     "  let qq: i64 = q(0); let h = g; return h(1); }\n"},
    {"coro_crash", 13,
     "fn body(a: i64) -> i64 { let f = fn(x: i64) -> i64 { return x + a; }; yield f(1); return f(2); }\n"
     "fn starter(c: i64) -> i64 { let g = fn(x: i64) -> i64 { return x + c; };\n"
     "  let r: i64 = coroutine_next(c); return r + g(0) - c; }\n"
     "fn main() -> i64 { let c = coroutine_start(&body, 5); let v: i64 = starter(c);\n"
     "  let w: i64 = coroutine_next(c); let k: i64 = gc_collect(); return v + w; }\n"},
    {"coro_hang", 13,
     "fn body(a: i64) -> i64 { let f = fn(x: i64) -> i64 { return x + a; }; yield f(1); return f(2); }\n"
     "fn starter(c: i64) -> i64 { let g = fn(x: i64) -> i64 { return x + c; };\n"
     "  let r: i64 = coroutine_next(c); return r + g(0) - c; }\n"
     "fn sib(n: i64) -> i64 { let q = fn(x: i64) -> i64 { return x + n; };\n"
     "  let k: i64 = gc_collect(); return q(0) - n; }\n"
     "fn main() -> i64 { let c = coroutine_start(&body, 5); let v: i64 = starter(c);\n"
     "  let w: i64 = coroutine_next(c); let z: i64 = sib(3); let k: i64 = gc_collect();\n"
     "  return v + w + z; }\n"},
    {"coro_susp", 40,
     "fn body(a: i64) -> i64 { let k: i64 = 40; let f = fn() -> i64 { return k; }; yield 1; return f(); }\n"
     "fn starter() -> i64 { let c = coroutine_start(&body, 0); let r: i64 = coroutine_next(c); return c; }\n"
     "fn main() -> i64 { let c: i64 = starter(); let freed: i64 = gc_collect();\n"
     "  let v: i64 = 123; let g = fn() -> i64 { return v; }; let gg: i64 = g();\n"
     "  return coroutine_next(c) + freed * 100; }\n"},
    {"coro_running", 7,
     "fn body(a: i64) -> i64 { let f = fn(x: i64) -> i64 { return x + a; }; yield 1;\n"
     "  let k: i64 = gc_collect(); let b: i64 = 999; let g = fn(x: i64) -> i64 { return x + b; };\n"
     "  let gg: i64 = g(0); return f(2) + k * 100; }\n"
     "fn first(c: i64) -> i64 { return coroutine_next(c); }\n"
     "fn main() -> i64 { let c = coroutine_start(&body, 5); let v: i64 = first(c);\n"
     "  let m: i64 = 3; let h = fn(x: i64) -> i64 { return x + m; };\n"
     "  let w: i64 = coroutine_next(c); return w + h(0) - 3; }\n"},
    {"coro_resumer", 40,
     "fn body(a: i64) -> i64 { let k: i64 = gc_collect(); let b: i64 = 999;\n"
     "  let g = fn(x: i64) -> i64 { return x + b; }; let gg: i64 = g(0); yield k; return 0; }\n"
     "fn main() -> i64 { let m: i64 = 40; let h = fn(x: i64) -> i64 { return x + m; };\n"
     "  let c = coroutine_start(&body, 5); let freed: i64 = coroutine_next(c);\n"
     "  return h(0) + freed * 100; }\n"},
    {"coro_trap", 40,
     "fn body(a: i64) -> i64 { let f = fn(x: i64) -> i64 { return x + a; };\n"
     "  let mut arr: i64[4]; let i: i64 = a + 10; arr[i] = 1; return f(1); }\n"
     "fn deep(c: i64) -> i64 { return coroutine_next(c); }\n"
     "fn main() -> i64 { let m: i64 = 40; let h = fn(x: i64) -> i64 { return x + m; };\n"
     "  let c = coroutine_start(&body, 5); let r: i64 = deep(c); let freed: i64 = gc_collect();\n"
     "  let v: i64 = 123; let g = fn(x: i64) -> i64 { return x + v; }; let gg: i64 = g(0);\n"
     "  return h(0); }\n"},
    // R7 (K5): coroutine_start still takes a bare `fn` (bodies come as
    // fn() -> i64 and fn(i64) -> i64), but the trampoline enters through the
    // two-word thunk with a zero 2nd word: a 2-param body reads b == 0, never
    // the thunk's leftover context_t*. Exit 2 (compile error) is also
    // accepted, for when sema enforces the exact entry shape.
    {"coro_two_params_no_leak", 42,
     "fn r(a: i64, b: i64) -> i64 { yield b; return b; }\n"
     "fn main() -> i64 { let c: i64 = coroutine_start(&r, 5);\n"
     "  let v: i64 = coroutine_next(c); let w: i64 = coroutine_next(c);\n"
     "  if (v == 0 && w == 0) { return 42; } return 99; }\n", 2},
#if !defined(_WIN32)
    // ~30 KB frames (sema's per-frame budget): run off the old 1 MiB coroutine
    // stack / 512 KiB worker stack (SIGBUS). Not on Windows: frames > 1 page
    // need stack probes the JIT does not emit (separate, pre-existing).
    {"big_frames_coroutine_trap", 3,
     "fn rec(n: i64) -> i64 { let mut a: u8[30000]; a[0] = 1 as u8; a[29999] = 1 as u8;\n"
     "  if (n == 0) { return 0; } return rec(n - 1) + (a[0] as i64) + (a[29999] as i64) - 1; }\n"
     "fn body(n: i64) -> i64 { return rec(n); }\n"
     "fn main() -> i64 { let c = coroutine_start(&body, 100000); let r: i64 = coroutine_next(c);\n"
     "  if (r == 100000) { return 1; } if (coroutine_done(c)) { return 3; } return 2; }\n"},
    {"big_frames_coroutine_ok", 0,
     "fn rec(n: i64) -> i64 { let mut a: u8[30000]; a[0] = 1 as u8;\n"
     "  if (n == 0) { return 0; } return rec(n - 1) + (a[0] as i64); }\n"
     "fn body(n: i64) -> i64 { return rec(n); }\n"
     "fn main() -> i64 { let c = coroutine_start(&body, 300); return coroutine_next(c) - 300; }\n"},
    {"big_frames_thread_trap", 3,
     "fn rec(n: i64) -> i64 { let mut a: u8[30000]; a[0] = 1 as u8; a[29999] = 1 as u8;\n"
     "  if (n == 0) { return 0; } return rec(n - 1) + (a[0] as i64) + (a[29999] as i64) - 1; }\n"
     "fn main() -> i64 { let t: i64 = thread_spawn(&rec, 100000); let r: i64 = thread_join(t);\n"
     "  return thread_trap_reason(t); }\n"},
    {"big_frames_thread_ok", 0,
     "fn rec(n: i64) -> i64 { let mut a: u8[30000]; a[0] = 1 as u8;\n"
     "  if (n == 0) { return 0; } return rec(n - 1) + (a[0] as i64); }\n"
     "fn main() -> i64 { let t: i64 = thread_spawn(&rec, 300); return thread_join(t) - 300; }\n"},
    // F81 on a worker (unattached heap): the collect loop is charged to the
    // shared budget through the worker's context -> the worker traps
    // BudgetExceeded (thread_trap_reason 2) instead of spinning for hours.
    {"worker_collect_metered", 2,
     "fn w(n: i64) -> i64 { let a: i64 = array_new(8, 4000000); array_set_i64(a, 0, 1);\n"
     "  let mut j: i64 = 0; while (j < 20000) { let p: i64 = gc_new(8); j = j + 1; }\n"
     "  let mut i: i64 = 0; while (i < n) { let k: i64 = gc_collect(); i = i + 1; } return 0; }\n"
     "fn main() -> i64 { let t: i64 = thread_spawn(&w, 1000000); let r: i64 = thread_join(t);\n"
     "  return thread_trap_reason(t); }\n"},
#endif
};

// RC19: every [E] child runs under its OWN deadline. std::system has no
// timeout, so one pre-fix hang (a deadlocked join, a spinning collect) used to
// stall the whole binary until ctest's 300 s TIMEOUT killed it, reporting no
// per-case result. Now a child past its deadline is SIGKILLed and that case
// alone FAILs with "timeout"; the remaining cases still run. The [E] phase as a
// whole is also capped (kEPhaseBudget) so even many hangs end well inside the
// ctest limit: once the phase budget is spent, each remaining child gets only
// what is left (at least kChildMinTimeout).
static constexpr int kChildTimeoutRc = -2;      // child killed at its deadline
static constexpr double kChildTimeoutS  = 30.0;   // per child (all pass in ~4 s total)
static constexpr double kEPhaseBudgetS  = 200.0;  // whole [E] phase (ctest TIMEOUT 300)
static constexpr double kChildMinTimeoutS = 1.0;

static double now_s() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

static std::string rc_text(int rc) {
    if (rc == kChildTimeoutRc) return "timeout";
    return std::to_string(rc);
}

#if !defined(_WIN32)
// Spawn argv[0] with stdout/stderr on /dev/null and wait at most timeout_s.
// Returns the exit status, 128+signal for a signalled child, kChildTimeoutRc
// when the deadline passed (the child is SIGKILLed and reaped), -1 on a spawn
// failure. posix_spawn: no async-signal-safety concerns in this (threaded)
// process, unlike fork.
static int run_child(const std::vector<std::string>& args, double timeout_s) {
    std::vector<char*> argv;
    for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);
    posix_spawn_file_actions_t fa;
    if (posix_spawn_file_actions_init(&fa) != 0) return -1;
    posix_spawn_file_actions_addopen(&fa, 1, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0);
    pid_t pid = -1;
    const int sr = posix_spawn(&pid, argv[0], &fa, nullptr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&fa);
    if (sr != 0) return -1;
    const double deadline = now_s() + timeout_s;
    for (;;) {
        int st = 0;
        const pid_t r = waitpid(pid, &st, WNOHANG);
        if (r == pid) {
            if (WIFEXITED(st)) return WEXITSTATUS(st);
            if (WIFSIGNALED(st)) return 128 + WTERMSIG(st);
            return -1;
        }
        if (r < 0 && errno != EINTR) return -1;
        if (now_s() >= deadline) {
            kill(pid, SIGKILL);
            while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
            return kChildTimeoutRc;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
}
#endif

static int run_cli(const std::string& cli, const std::string& file, bool gc_env,
                   double timeout_s) {
#if defined(_WIN32)
    // Not registered on Windows (CMakeLists: Apple arm64 only); no deadline.
    (void)timeout_s;
    std::string cmd = "\"" + cli + "\" run \"" + file + "\" --fn main";
    if (gc_env) cmd += " --gc-env";
    cmd = "\"" + cmd + " >NUL 2>&1\"";
    return std::system(cmd.c_str());
#else
    std::vector<std::string> args{cli, "run", file, "--fn", "main"};
    if (gc_env) args.push_back("--gc-env");
    return run_child(args, timeout_s);
#endif
}

static void part_e(const char* cli) {
    std::printf("=== [E] --gc-env scripts (ember_cli) ===\n");
#if !defined(_WIN32)
    {
        // RC19 harness self-check: a child that outlives its deadline is
        // killed and reported as a timeout promptly (pre-fix, std::system
        // waited the full 30 s here — and forever for a real hang).
        const double t0 = now_s();
        const int rc = run_child({"/bin/sleep", "30"}, 1.0);
        const double took = now_s() - t0;
        std::string msg = "E0 RC19: a child past its deadline is killed and reported (got " +
                          rc_text(rc) + " after " + std::to_string(int(took * 1000)) + " ms)";
        ck(rc == kChildTimeoutRc && took < 10.0, msg.c_str());
    }
#endif
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path dir = fs::temp_directory_path(ec) / "ember_conc_fix_regression";
    fs::create_directories(dir, ec);
#if defined(_WIN32) || defined(__APPLE__) || (defined(__linux__) && defined(__aarch64__))
    const bool have_coroutines = true;
#else
    const bool have_coroutines = false;   // coroutine extension is a stub here
#endif
    const double phase_deadline = now_s() + kEPhaseBudgetS;
    for (const Script& s : kScripts) {
        if (!have_coroutines && (std::strncmp(s.name, "coro_", 5) == 0 ||
                                 std::strstr(s.name, "_coroutine_") != nullptr)) continue;
        fs::path p = dir / (std::string(s.name) + ".ember");
        { std::ofstream f(p); f << s.src; }
        const bool gc_env = std::strncmp(s.name, "big_frames_", 11) != 0;
        double timeout_s = phase_deadline - now_s();
        if (timeout_s > kChildTimeoutS) timeout_s = kChildTimeoutS;
        if (timeout_s < kChildMinTimeoutS) timeout_s = kChildMinTimeoutS;
        int rc = run_cli(cli, p.string(), gc_env, timeout_s);
        int want = s.expect & 0xFF;
        std::string msg = std::string("E ") + s.name + (gc_env ? " (--gc-env)" : "") + " exits " +
                          std::to_string(want) + " (got " + rc_text(rc) + ")";
        ck(rc == want || (s.alt >= 0 && rc == s.alt), msg.c_str());
    }
}

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    part_a();
    part_b();
    part_c();
    part_d();
    part_f();
    part_g();
    if (argc > 1) part_e(argv[1]);
    else std::printf("=== [E] skipped (no ember_cli path given) ===\n");
    std::printf("\nconc_fix_regression_test: %s\n", g_fail ? "FAIL" : "PASS");
    return g_fail ? 1 : 0;
}
