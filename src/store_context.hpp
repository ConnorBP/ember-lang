// store_context.hpp - per-context quotas for the extension value stores
// (HandleTable<T>, src/handle_table.hpp).
//
// Every extension store allocation charges a StoreQuota: handles_used += 1 and
// bytes_used += payload + STORE_HANDLE_OVERHEAD. The quota that is charged is
// the one of the CONTEXT the calling thread is running, found with
// store_context():
//   1. the thread-local scope (StoreContextScope, opened by every host that
//      runs script code: CLI, engine safe-call API, interpret_thin_* entries,
//      wasm/stub/console hosts), else
//   2. tls_worker_context (an in-context thread_spawn worker), else
//   3. nullptr: the PROCESS-DEFAULT quota (same default limits, no trap
//      delivery: the native just returns 0, exactly as before this existed).
//
// Exhausting the quota (or a bad_alloc) makes the allocating native return 0
// and raises TrapReason::OutOfMemory on the context as a PENDING trap
// (raise_pending_trap, context.hpp). The interpreter traps right after the
// native; JIT code traps at the next budget check; every host reads the reason
// with effective_trap(). Free and reset credit the entry's own quota (the entry
// keeps a shared_ptr to the quota that was charged), so a context that dies
// before its handles cannot leave dangling accounting.
#pragma once
#include <atomic>
#include <cstdint>
#include <memory>

namespace ember {

struct context_t;

// Defaults (docs/spec/SAFETY_AND_SANDBOX.md section 8): 4x the largest in-tree
// measured peak, rounded up to a power of two. 0 = unlimited.
inline constexpr uint64_t DEFAULT_STORE_BYTES_LIMIT   = 256ull << 20;   // 256 MiB
inline constexpr uint64_t DEFAULT_STORE_HANDLES_LIMIT = 1ull << 22;      // 4,194,304
// Fixed bookkeeping charged per live handle on top of the payload, so the byte
// quota also bounds a flood of tiny objects (vec3, atomics, empty strings).
inline constexpr uint64_t STORE_HANDLE_OVERHEAD = 64;

struct StoreQuota {
    std::atomic<uint64_t> bytes_used{0};
    std::atomic<uint64_t> handles_used{0};
    std::atomic<uint64_t> peak_bytes{0};     // diagnostic (EMBER_STORE_QUOTA_REPORT)
    std::atomic<uint64_t> peak_handles{0};
    uint64_t bytes_limit   = DEFAULT_STORE_BYTES_LIMIT;     // 0 = unlimited
    uint64_t handles_limit = DEFAULT_STORE_HANDLES_LIMIT;   // 0 = unlimited
    StoreQuota() = default;
    StoreQuota(const StoreQuota&) = delete;
    StoreQuota& operator=(const StoreQuota&) = delete;
    // Measurement builds only: compiled with -DEMBER_STORE_QUOTA_REPORT_HOOK=1, it
    // appends "<pid> <peak_bytes> <peak_handles>" to $EMBER_STORE_QUOTA_REPORT
    // (used to size the default quotas). Shipped builds never write a file here.
    ~StoreQuota();
    // --mem-limit: bytes_limit = n; 0 lifts both caps.
    void set_mem_limit(uint64_t n) {
        bytes_limit = n;
        handles_limit = n == 0 ? 0 : DEFAULT_STORE_HANDLES_LIMIT;
    }
};

inline thread_local context_t* tls_store_context = nullptr;

// The context the calling thread charges (see above); nullptr = none.
context_t* store_context();
// The quota to charge for the calling thread: the context's, else the process default.
std::shared_ptr<StoreQuota> store_current_quota();
// The process-default quota.
StoreQuota& store_process_quota();

// RAII: declare which context this thread runs. Safe across setjmp/longjmp when
// declared in the frame that holds the checkpoint.
class StoreContextScope {
public:
    explicit StoreContextScope(context_t* c) : prev_(tls_store_context) { tls_store_context = c; }
    ~StoreContextScope() { tls_store_context = prev_; }
    StoreContextScope(const StoreContextScope&) = delete;
    StoreContextScope& operator=(const StoreContextScope&) = delete;
private:
    context_t* prev_;
};

// ---- charging (used by HandleTable; never raises: failures are NOTED and
//      delivered by store_flush() after the table lock is released) ----
// Charges one handle + `payload` + overhead. On success `q` holds the charged quota.
bool store_charge(uint64_t payload, std::shared_ptr<StoreQuota>& q);
// Charge/credit a payload delta against an existing quota (growth/shrink).
bool store_charge_delta(StoreQuota& q, int64_t delta);
// Credit `bytes` and `handles` (free / reset / failed-alloc rollback).
void store_credit(StoreQuota& q, uint64_t bytes, uint64_t handles);

namespace store_detail {
enum FailKind : uint8_t { FailNone = 0, FailQuota = 1, FailAlloc = 2,
                          FailCap = 3 /* request over the per-object / per-store cap */ };
struct Pending {
    const char* what = nullptr;
    FailKind kind = FailNone;
    bool rss_check = false;
    bool any = false;
};
inline thread_local Pending tl_pending;
}  // namespace store_detail

inline void store_note_failure(const char* what, store_detail::FailKind kind) {
    auto& p = store_detail::tl_pending;
    if (!p.any || p.kind == store_detail::FailNone) {
        p.what = what ? what : "store";
        p.kind = kind;
    }
    p.any = true;
}
void store_flush_slow();
// Deliver noted failures (OutOfMemory) and the throttled RSS check. Called by
// HandleTable AFTER its mutex is released. One thread-local read when idle.
inline void store_flush() {
    if (store_detail::tl_pending.any) store_flush_slow();
}

}  // namespace ember
