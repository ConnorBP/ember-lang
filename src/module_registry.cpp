// ember module registry impl (docs/MODULES.md Section 2).
//
// See module_registry.hpp for the design and the REGISTRY-BASE STABILITY
// INVARIANT. The implementation is small: size-at-construction +
// fill-by-index + no-grow-past-capacity, so `entries_.data()` (== `base()`)
// never moves after construction.

#include "module_registry.hpp"

#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace ember {

ModuleRegistry::ModuleRegistry(uint32_t capacity)
    : capacity_(capacity) {
    // Size the backing storage NOW so base() is stable from construction.
    // fill-by-index in register_module never reallocates; capacity is a hard
    // ceiling (registering past it is a hard error, not a silent grow - see
    // the header's REGISTRY-BASE STABILITY INVARIANT).
    entries_.assign(static_cast<size_t>(capacity), nullptr);
    names_.resize(static_cast<size_t>(capacity));
    by_name_.reserve(static_cast<size_t>(capacity));
    // v1.0 Tier 2: size the handle-records array up front too (same stability
    // invariant — handle_records_base() must never move). Zero-filled so an
    // unregistered id has a null dispatch / 0 slot_count (a cross-module handle
    // into it fails the guard's range or slot_count check and traps).
    handle_records_.assign(static_cast<size_t>(capacity), ModuleHandleRecord{nullptr, nullptr, 0});
    // X1 redesign: size the per-module dispatch-slot-count array up front too
    // (same stability invariant — sized at construction, filled by index, never
    // grown). Zero-filled so an unregistered/unpublished id has a 0 dispatch
    // size and a CallCrossModule into it fails the validator's slot range
    // check (the secure default — a module that did not publish its dispatch
    // size cannot be the validated target of a cross-module direct dispatch).
    dispatch_slot_counts_.assign(static_cast<size_t>(capacity), 0);
    // Red 7 (§10.2): allocate the per-module atomic dispatch-record pointer
    // array. Sized to capacity at construction (same stability invariant);
    // dispatch_records_base() never moves. Value-initialized (null) so an
    // unregistered/unpublished id has no keyed record (dispatch_mode returns
    // Identity, counts fall back to the legacy single count).
    dispatch_records_ = std::make_unique<std::atomic<const ModuleDispatchRecord*>[]>(
        static_cast<size_t>(capacity));
}

namespace {
// Lock-free JIT readers load these words concurrently with a reload; write
// them with atomic stores so no reader ever sees a torn word.
template <class T>
inline void publish_word(T& slot, T v) { __atomic_store_n(&slot, v, __ATOMIC_RELEASE); }
template <class T>
inline T read_word(const T& slot) { return __atomic_load_n(&slot, __ATOMIC_ACQUIRE); }

// Argument checks shared by register_module + publish_module_generation (no
// mutation).
bool registration_args_ok(void* dispatch_table_base, void* allowlist_base,
                          int64_t slot_count, std::string* err) {
    if (!dispatch_table_base) {
        if (err) *err = "ModuleRegistry: null dispatch table base";
        return false;
    }
    if (slot_count < 0 || (slot_count > 0 && !allowlist_base)) {
        if (err) *err = "ModuleRegistry: invalid function-handle allowlist registration";
        return false;
    }
    return true;
}
} // namespace

// mu_ held. Reload: swap an existing id's identity table + handle record.
// The handle guard's range is shrunk first, then the pointers are swapped,
// then it is widened to the new count, so a guard that reads the count after
// the swap never sees the old (larger) count with the new tables.
void ModuleRegistry::swap_tables_locked(uint32_t id, void* dispatch_table_base,
                                        void* allowlist_base, int64_t slot_count) {
    ModuleHandleRecord& hr = handle_records_[id];
    const int64_t old_count = read_word(hr.slot_count);
    publish_word(hr.slot_count, old_count < slot_count ? old_count : slot_count);
    publish_word(hr.allowlist_base, allowlist_base);
    publish_word(hr.dispatch_base, dispatch_table_base);
    publish_word(hr.slot_count, slot_count);
    publish_word(entries_[id], dispatch_table_base);
}

// mu_ held. Republish an id's dispatch-slot count around a table swap: the
// smaller of old/new first (call before the swap), the new count after.
void ModuleRegistry::shrink_dispatch_count_locked(uint32_t id, int64_t count) {
    const int64_t old_count = read_word(dispatch_slot_counts_[id]);
    publish_word(dispatch_slot_counts_[id], old_count < count ? old_count : count);
}

// mu_ held. Claim the next dense id for `name` and fill its table + handle
// record. The id is NOT yet visible (next_id_ unchanged): the caller bumps
// next_id_ last. Returns UINT32_MAX (and sets *err) on capacity exhaustion.
uint32_t ModuleRegistry::add_locked(const std::string& name, void* dispatch_table_base,
                                    void* allowlist_base, int64_t slot_count,
                                    std::string* err) {
    if (next_id_ >= capacity_) {
        if (err) *err = "ModuleRegistry: capacity exhausted (registered " +
                        std::to_string(next_id_) + " of " +
                        std::to_string(capacity_) + "; grow is forbidden by the "
                        "REGISTRY-BASE STABILITY INVARIANT - raise the registry's "
                        "construction capacity)";
        return UINT32_MAX;
    }
    uint32_t id = next_id_;
    names_[id]  = name;
    by_name_.emplace(name, id);
    publish_word(handle_records_[id].dispatch_base, dispatch_table_base);
    publish_word(handle_records_[id].allowlist_base, allowlist_base);
    publish_word(handle_records_[id].slot_count, slot_count);
    publish_word(entries_[id], dispatch_table_base);
    return id;
}

uint32_t ModuleRegistry::register_module(const std::string& name,
                                         void* dispatch_table_base,
                                         std::string* err,
                                         void* allowlist_base,
                                         int64_t slot_count) {
    if (!registration_args_ok(dispatch_table_base, allowlist_base, slot_count, err))
        return UINT32_MAX;
    std::lock_guard<std::mutex> lk(*mu_);
    // Reload (Section 4): same name -> update the existing entry's table pointer,
    // keep the id. Callers that cached (module_id, slot) pick up the new table
    // on the next call. The published keyed record + dispatch-slot count are
    // left as they are: until the caller republishes them, keyed readers keep
    // resolving the previous (still complete, still live) generation through
    // the old record, never "no record" over the new table (Red 7). A caller
    // that changes the record must publish it (publish_dispatch_record, or
    // nullptr for an identity relink) - publish_module_generation does all of
    // it in one ordered step.
    auto it = by_name_.find(name);
    if (it != by_name_.end()) {
        uint32_t id = it->second;
        swap_tables_locked(id, dispatch_table_base, allowlist_base, slot_count);
        return id;
    }

    // New registration: assign the next dense id.
    uint32_t id = add_locked(name, dispatch_table_base, allowlist_base, slot_count, err);
    if (id == UINT32_MAX) return id;
    publish_word(next_id_, id + 1);   // the id becomes visible last
    return id;
}

// F182: one ordered publication of a module generation (table + handle record
// + dispatch-slot count + keyed record). See the header for the ordering
// contract; the point is that a concurrent reader always sees either the
// whole old generation or the whole new one.
uint32_t ModuleRegistry::publish_module_generation(const std::string& name,
                                                   void* dispatch_table_base,
                                                   int64_t dispatch_slot_count,
                                                   const ModuleDispatchRecord* rec,
                                                   std::string* err,
                                                   void* allowlist_base,
                                                   int64_t slot_count) {
    if (!registration_args_ok(dispatch_table_base, allowlist_base, slot_count, err))
        return UINT32_MAX;
    if (dispatch_slot_count < 0) {
        if (err) *err = "ModuleRegistry: negative dispatch slot count";
        return UINT32_MAX;
    }
    std::lock_guard<std::mutex> lk(*mu_);
    auto it = by_name_.find(name);
    if (it != by_name_.end()) {
        uint32_t id = it->second;
        if (rec) {
            // Keyed (record-carrying) generation: the complete new record
            // first - it names its own physical table, so keyed readers move
            // to the new generation in one step - then the identity words.
            dispatch_records_[id].store(rec, std::memory_order_release);
            shrink_dispatch_count_locked(id, dispatch_slot_count);
            swap_tables_locked(id, dispatch_table_base, allowlist_base, slot_count);
            publish_word(dispatch_slot_counts_[id], dispatch_slot_count);
        } else {
            // Identity generation: swap the table + count while any previous
            // keyed record still answers readers coherently, THEN unpublish
            // the record so readers fall to the (already new) identity words.
            shrink_dispatch_count_locked(id, dispatch_slot_count);
            swap_tables_locked(id, dispatch_table_base, allowlist_base, slot_count);
            publish_word(dispatch_slot_counts_[id], dispatch_slot_count);
            dispatch_records_[id].store(nullptr, std::memory_order_release);
        }
        return id;
    }
    uint32_t id = add_locked(name, dispatch_table_base, allowlist_base, slot_count, err);
    if (id == UINT32_MAX) return id;
    publish_word(dispatch_slot_counts_[id], dispatch_slot_count);
    dispatch_records_[id].store(rec, std::memory_order_release);
    publish_word(next_id_, id + 1);   // the id becomes visible last
    return id;
}

void* ModuleRegistry::resolve(uint32_t module_id) const {
    if (module_id >= read_word(next_id_)) return nullptr;  // out of range -> nullptr (header docstring)
    return read_word(entries_[module_id]);
}

void* ModuleRegistry::base() const {
    return const_cast<void*>(static_cast<const void*>(entries_.data()));
}

uint32_t ModuleRegistry::count() const { return read_word(next_id_); }

uint32_t ModuleRegistry::find_by_name(const std::string& name) const {
    std::lock_guard<std::mutex> lk(*mu_);
    auto it = by_name_.find(name);
    if (it == by_name_.end()) return UINT32_MAX;
    return it->second;
}

const std::string& ModuleRegistry::name_of(uint32_t module_id) const {
    static const std::string empty;
    if (module_id >= read_word(next_id_)) return empty;
    return names_[module_id];   // written once, before the id became visible
}

// Preflight: mirror register_module's acceptance conditions WITHOUT mutating.
// Same failure modes (null base, invalid allowlist is N/A here since the host
// boundary registers __main__ with the default no-allowlist), same id
// assignment (existing id for a reload, next dense id for a new name). The
// only side-effect-free read is by_name_ + next_id_ + capacity_ (all stable
// during a single publication sequence).
uint32_t ModuleRegistry::preflight_register_module(const std::string& name,
                                                    void* dispatch_table_base,
                                                    std::string* err) const {
    if (!dispatch_table_base) {
        if (err) *err = "ModuleRegistry: null dispatch table base";
        return UINT32_MAX;
    }
    std::lock_guard<std::mutex> lk(*mu_);
    auto it = by_name_.find(name);
    if (it != by_name_.end()) return it->second;  // reload keeps the id
    if (next_id_ >= capacity_) {
        if (err) *err = "ModuleRegistry: capacity exhausted (registered " +
                        std::to_string(next_id_) + " of " +
                        std::to_string(capacity_) + "; grow is forbidden by the "
                        "REGISTRY-BASE STABILITY INVARIANT - raise the registry's "
                        "construction capacity)";
        return UINT32_MAX;
    }
    return next_id_;  // the id a new registration would assign
}

// v1.0 Tier 2 cross-module handles: the per-module records table accessors.
void* ModuleRegistry::handle_records_base() const {
    return const_cast<void*>(static_cast<const void*>(handle_records_.data()));
}

uint32_t ModuleRegistry::handle_records_count() const { return read_word(next_id_); }

ModuleHandleRecord ModuleRegistry::handle_record(uint32_t module_id) const {
    if (module_id >= read_word(next_id_)) return ModuleHandleRecord{nullptr, nullptr, 0};
    const ModuleHandleRecord& hr = handle_records_[module_id];
    return ModuleHandleRecord{read_word(hr.dispatch_base), read_word(hr.allowlist_base),
                              read_word(hr.slot_count)};
}

// v5 IR CallCrossModule dispatch-slot validation (X1 redesign). See the header
// docstring for the threat model. These mirror handle_record's range-checked,
// zero-on-out-of-range shape so a host can read a count for any id without a
// separate count() guard.
int64_t ModuleRegistry::dispatch_slot_count(uint32_t module_id) const {
    if (module_id >= read_word(next_id_)) return 0;
    return read_word(dispatch_slot_counts_[module_id]);
}

void ModuleRegistry::set_dispatch_slot_count(uint32_t module_id, int64_t count) {
    std::lock_guard<std::mutex> lk(*mu_);
    if (module_id >= next_id_) return;  // defensive; register_module failed
    publish_word(dispatch_slot_counts_[module_id], (count > 0) ? count : int64_t(0));
}

// ─── Red 7: atomic ModuleDispatchRecord publication (§10.2) ───────────────
//
// publish_dispatch_record: one release-store publishes the complete immutable
// generation. Readers acquire-load one coherent record (mode + counts + table
// + allowlist + routes + domains together). This replaces the pre-Red-7
// hazard where a reload touched the table pointer, allowlist, and slot count
// as SEPARATE observable updates.
void ModuleRegistry::publish_dispatch_record(uint32_t module_id,
                                              const ModuleDispatchRecord* rec) {
    std::lock_guard<std::mutex> lk(*mu_);
    if (module_id >= capacity_) return;  // defensive; out-of-range id
    dispatch_records_[module_id].store(rec, std::memory_order_release);
}

const ModuleDispatchRecord* ModuleRegistry::dispatch_record(uint32_t module_id) const {
    if (module_id >= capacity_) return nullptr;  // out-of-range id
    return dispatch_records_[module_id].load(std::memory_order_acquire);
}

void* ModuleRegistry::dispatch_records_base() const {
    return static_cast<void*>(dispatch_records_.get());
}

DispatchMode ModuleRegistry::dispatch_mode(uint32_t module_id) const {
    const ModuleDispatchRecord* rec = dispatch_record(module_id);
    if (rec) return rec->mode;
    return DispatchMode::Identity;  // no published record → identity/legacy
}

uint32_t ModuleRegistry::logical_slot_count(uint32_t module_id) const {
    const ModuleDispatchRecord* rec = dispatch_record(module_id);
    if (rec) return rec->logical_slot_count;
    // Identity/legacy: fall back to the single count (logical == physical).
    if (module_id >= read_word(next_id_)) return 0;
    int64_t c = read_word(dispatch_slot_counts_[module_id]);
    return c > 0 ? uint32_t(c) : 0u;
}

uint32_t ModuleRegistry::physical_slot_count(uint32_t module_id) const {
    const ModuleDispatchRecord* rec = dispatch_record(module_id);
    if (rec) return rec->physical_slot_count;
    // Identity/legacy: fall back to the single count (logical == physical).
    if (module_id >= read_word(next_id_)) return 0;
    int64_t c = read_word(dispatch_slot_counts_[module_id]);
    return c > 0 ? uint32_t(c) : 0u;
}

} // namespace ember
