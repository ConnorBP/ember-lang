#include "store_context.hpp"

#include "context.hpp"
#include "safety.hpp"

#include <cstdio>
#include <cstdlib>
#include <string>
#if defined(_WIN32)
#include <process.h>
#else
#include <unistd.h>
#endif

namespace ember {

StoreQuota::~StoreQuota() {
#if defined(EMBER_STORE_QUOTA_REPORT_HOOK) && EMBER_STORE_QUOTA_REPORT_HOOK
    // Measurement-only hook (see store_context.hpp). Off in every shipped build:
    // a library destructor must not write to an environment-chosen path.
    const uint64_t ph = peak_handles.load(std::memory_order_relaxed);
    if (ph == 0) return;
    const char* path = std::getenv("EMBER_STORE_QUOTA_REPORT");
    if (!path || !*path) return;
    if (FILE* f = std::fopen(path, "a")) {
#if defined(_WIN32)
        const long pid = long(_getpid());
#else
        const long pid = long(getpid());
#endif
        std::fprintf(f, "%ld %llu %llu\n", pid,
                     (unsigned long long)peak_bytes.load(std::memory_order_relaxed),
                     (unsigned long long)ph);
        std::fclose(f);
    }
#endif
}

static const std::shared_ptr<StoreQuota>& process_quota_sp() {
    static std::shared_ptr<StoreQuota> q = std::make_shared<StoreQuota>();
    return q;
}

StoreQuota& store_process_quota() { return *process_quota_sp(); }

context_t* store_context() {
    if (tls_store_context) return tls_store_context;
    return tls_worker_context;
}

std::shared_ptr<StoreQuota> store_current_quota() {
    context_t* c = store_context();
    if (c && c->store_quota) return c->store_quota;
    return process_quota_sp();
}

static void bump_peak(std::atomic<uint64_t>& peak, uint64_t v) {
    uint64_t p = peak.load(std::memory_order_relaxed);
    while (v > p && !peak.compare_exchange_weak(p, v, std::memory_order_relaxed)) {}
}

// Cumulative growth charged by the whole process; every 64 MiB crossing
// schedules a safety::check_memory_limit() (the RSS failsafe) for store_flush.
static std::atomic<uint64_t> g_charged_total{0};
static constexpr uint64_t RSS_CHECK_STEP = 64ull << 20;

static void note_growth(uint64_t bytes) {
    const uint64_t before = g_charged_total.fetch_add(bytes, std::memory_order_relaxed);
    if ((before / RSS_CHECK_STEP) != ((before + bytes) / RSS_CHECK_STEP)) {
        store_detail::tl_pending.rss_check = true;
        store_detail::tl_pending.any = true;
    }
}

static bool try_add(StoreQuota& q, uint64_t bytes, uint64_t handles) {
    const uint64_t nb = q.bytes_used.fetch_add(bytes, std::memory_order_relaxed) + bytes;
    const uint64_t nh = q.handles_used.fetch_add(handles, std::memory_order_relaxed) + handles;
    if (nb < bytes || nh < handles ||
        (q.bytes_limit != 0 && nb > q.bytes_limit) ||
        (q.handles_limit != 0 && nh > q.handles_limit)) {
        q.bytes_used.fetch_sub(bytes, std::memory_order_relaxed);
        q.handles_used.fetch_sub(handles, std::memory_order_relaxed);
        return false;
    }
    bump_peak(q.peak_bytes, nb);
    if (handles) bump_peak(q.peak_handles, nh);
    return true;
}

bool store_charge(uint64_t payload, std::shared_ptr<StoreQuota>& q) {
    if (payload > UINT64_MAX - STORE_HANDLE_OVERHEAD) {
        q.reset();
        return false;
    }
    q = store_current_quota();
    const uint64_t total = payload + STORE_HANDLE_OVERHEAD;
    if (!try_add(*q, total, 1)) {
        q.reset();
        return false;
    }
    note_growth(total);
    return true;
}

bool store_charge_delta(StoreQuota& q, int64_t delta) {
    if (delta > 0) {
        if (!try_add(q, uint64_t(delta), 0)) return false;
        note_growth(uint64_t(delta));
    } else if (delta < 0) {
        q.bytes_used.fetch_sub(uint64_t(-delta), std::memory_order_relaxed);
    }
    return true;
}

void store_credit(StoreQuota& q, uint64_t bytes, uint64_t handles) {
    q.bytes_used.fetch_sub(bytes, std::memory_order_relaxed);
    q.handles_used.fetch_sub(handles, std::memory_order_relaxed);
}

void store_flush_slow() {
    auto& p = store_detail::tl_pending;
    const bool rss = p.rss_check;
    const store_detail::FailKind kind = p.kind;
    const char* what = p.what;
    p = store_detail::Pending{};
    if (kind != store_detail::FailNone) {
        if (context_t* c = store_context()) {
            std::string d = std::string(what ? what : "store") +
                (kind == store_detail::FailQuota ? " quota exceeded"
                 : kind == store_detail::FailCap ? " size cap exceeded"
                                                 : " allocation failed");
            raise_pending_trap(c, TrapReason::OutOfMemory, d.c_str());
        }
    }
    if (rss) safety::check_memory_limit();
}

}  // namespace ember
