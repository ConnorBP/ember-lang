// handle_table.hpp - generation-tagged handle table shared by every extension
// value store (strings, arrays, maps, vec/quat/mat, sync objects, threads,
// coroutines, lifecycle routines, io dirs/procs).
//
// Handle layout:  (int64_t(gen) << 32) | (index + 1)
//   * 0 is the null handle and is never issued; every issued handle is > 0
//     (gen is 31 bits, so the sign bit stays clear).
//   * gen starts at the table's epoch (0 in a fresh process, so the first
//     handle of a fresh table is still 1) and is bumped when the slot is freed.
//     A stale handle (freed, or freed and reused) therefore never matches the
//     live generation and is rejected: false / 0 / nullopt. The native then
//     returns 0 or does nothing -- that is the defined error. A stale or forged
//     handle never acts on another live object.
//   * reset() clears every entry and moves the epoch to (highest generation
//     ever issued + 1), so every pre-reset handle fails too. A slot whose
//     generation would pass 2^31-1 is retired and never reused; a table whose
//     epoch would pass 2^31-1 stops issuing handles (alloc returns 0).
//   * Handle values can exceed 2^32 after a slot is reused or the table is
//     reset: do not keep handles in 32-bit fields. Handles above 2^53 lose
//     precision if they cross into JS as numbers; the epoch bump is kept
//     minimal so generations stay far below 2^21 in practice.
//
// LOCK RULES (every store follows them):
//   a. Nothing blocking or re-entrant runs under the table mutex: no script
//      code, no queue wait, no thread join, no fiber switch, no call back into
//      the same table, no trap delivery.
//   b. Stores whose objects block or run code (sync atomics/swapbuf/spsc/mpsc/
//      mpmc, thread, coroutine, lifecycle routines, io procs) hold
//      std::shared_ptr<Slot> as T. Callers copy_out() the shared_ptr and work
//      outside the lock.
//   c. A native that takes two handles of ONE table (concat, copy, compare,
//      append) never nests with()/lock(): it takes one lock() (or locked())
//      and get()s both handles from it, or copy_out()s the source and then
//      with()s the destination.
//   d. GC trace callbacks (ext_array / ext_map walk their stores, ext_vec too)
//      use for_each(). The lock order is documented in ext_array.cpp: a trace
//      callback takes the table mutex during collect(); mutations hold the
//      table mutex but only call gc_write_barrier (no mutex, never collects).
//   e. Existing per-store caps stay (MAX_MAPS, MAX_STORE_SLOTS, 1 GiB
//      container caps).
#pragma once
#include <cstdint>
#include <mutex>
#include <optional>
#include <utility>
#include <vector>

namespace ember {

template <class T>
class HandleTable {
public:
    static constexpr uint32_t MAX_GEN = 0x7FFFFFFFu;

    // A held table lock. get/alloc/free operate without re-locking. Pointers
    // returned by get() stay valid until the next alloc() on this Locked (the
    // entry vector may grow) or until the Locked is destroyed.
    class Locked {
    public:
        explicit Locked(HandleTable& t) : t_(t), lk_(t.mu_) {}
        T* get(int64_t h) { return t_.get_unlocked(h); }
        int64_t alloc(T&& v, uint64_t bytes = 0, const char* what = nullptr) {
            return t_.alloc_unlocked(std::move(v), bytes, what);
        }
        bool free(int64_t h) { return t_.free_unlocked(h); }
        size_t live() const { return t_.live_; }
    private:
        HandleTable& t_;
        std::unique_lock<std::mutex> lk_;
    };

    HandleTable() = default;
    // Start at a given epoch (tests use this to reach the generation ceiling).
    explicit HandleTable(uint32_t epoch) : epoch_(epoch), max_gen_(epoch) {}

    Locked lock() { return Locked(*this); }

    // Returns 0 on failure (table exhausted or allocation failure).
    int64_t alloc(T&& v, uint64_t bytes = 0, const char* what = nullptr) {
        std::lock_guard<std::mutex> g(mu_);
        return alloc_unlocked(std::move(v), bytes, what);
    }

    // Run f(T&) under the lock. False if the handle is stale, forged or null.
    template <class F>
    bool with(int64_t h, F&& f) {
        std::lock_guard<std::mutex> g(mu_);
        T* p = get_unlocked(h);
        if (!p) return false;
        f(*p);
        return true;
    }

    // Copy the value out (for shared_ptr slots: copies the pointer).
    std::optional<T> copy_out(int64_t h) {
        std::lock_guard<std::mutex> g(mu_);
        T* p = get_unlocked(h);
        if (!p) return std::nullopt;
        return std::optional<T>(*p);
    }

    // Hook for growth accounting (per-context quotas): currently always true.
    bool charge(int64_t h, int64_t /*delta_bytes*/) {
        std::lock_guard<std::mutex> g(mu_);
        return get_unlocked(h) != nullptr;
    }

    bool free(int64_t h) {
        std::lock_guard<std::mutex> g(mu_);
        return free_unlocked(h);
    }

    // Drop every entry; every handle issued before this call is rejected.
    void reset() {
        std::lock_guard<std::mutex> g(mu_);
        reset_unlocked();
    }
    // Same, but hands each live value to f(T&) first (still under the lock).
    template <class F>
    void reset_with(F&& f) {
        std::lock_guard<std::mutex> g(mu_);
        for (auto& e : e_) if (e.live) f(*e.val);
        reset_unlocked();
    }

    size_t live() {
        std::lock_guard<std::mutex> g(mu_);
        return live_;
    }

    // f(int64_t handle, T&) for every live entry, under the lock.
    template <class F>
    void for_each(F&& f) {
        std::lock_guard<std::mutex> g(mu_);
        for (size_t i = 0; i < e_.size(); ++i)
            if (e_[i].live) f(make_handle(e_[i].gen, i), *e_[i].val);
    }

    // Number of slots ever created (live + free + retired); test/diagnostic.
    size_t slots() {
        std::lock_guard<std::mutex> g(mu_);
        return e_.size();
    }

private:
    struct Entry {
        std::optional<T> val;
        uint32_t gen = 0;
        bool live = false;
        uint64_t bytes = 0;
    };

    static int64_t make_handle(uint32_t gen, size_t idx) {
        return (int64_t(gen) << 32) | int64_t(idx + 1);
    }

    T* get_unlocked(int64_t h) {
        if (h <= 0) return nullptr;
        const uint64_t lo = uint64_t(h) & 0xFFFFFFFFull;
        const uint64_t gen = uint64_t(h) >> 32;
        if (lo == 0 || lo > e_.size()) return nullptr;
        Entry& e = e_[size_t(lo - 1)];
        if (!e.live || e.gen != gen) return nullptr;
        return &*e.val;
    }

    int64_t alloc_unlocked(T&& v, uint64_t bytes, const char* /*what*/) {
        if (exhausted_) return 0;
        try {
            size_t idx;
            if (!free_.empty()) {
                idx = free_.back();
                free_.pop_back();
            } else {
                if (e_.size() >= 0xFFFFFFFEull) return 0;
                e_.emplace_back();
                idx = e_.size() - 1;
                e_[idx].gen = epoch_;
            }
            Entry& e = e_[idx];
            e.val.emplace(std::move(v));
            e.live = true;
            e.bytes = bytes;
            ++live_;
            if (!issued_any_ || e.gen > max_gen_) max_gen_ = e.gen;
            issued_any_ = true;
            return make_handle(e.gen, idx);
        } catch (...) {
            return 0;
        }
    }

    bool free_unlocked(int64_t h) {
        if (!get_unlocked(h)) return false;
        const size_t idx = size_t((uint64_t(h) & 0xFFFFFFFFull) - 1);
        Entry& e = e_[idx];
        e.val.reset();
        e.live = false;
        e.bytes = 0;
        --live_;
        if (e.gen >= MAX_GEN) return true;  // retired: never reused
        ++e.gen;
        free_.push_back(uint32_t(idx));
        return true;
    }

    void reset_unlocked() {
        e_.clear();
        free_.clear();
        live_ = 0;
        if (issued_any_) {
            if (max_gen_ >= MAX_GEN) exhausted_ = true;
            else epoch_ = max_gen_ + 1;
            max_gen_ = epoch_;
        }
        issued_any_ = false;
    }

    std::mutex mu_;
    std::vector<Entry> e_;
    std::vector<uint32_t> free_;
    uint32_t epoch_ = 0;
    uint32_t max_gen_ = 0;
    bool issued_any_ = false;
    bool exhausted_ = false;
    size_t live_ = 0;
};

}  // namespace ember
