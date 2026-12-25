// list_store.hpp - the memory behind growable lists `T[..]` (GA-LANG-14 phase 2).
// Design: docs/planning/plan_TYPED_CONTAINERS.md sections 4.2 to 4.11.
//
// A list is a fixed PLACE in the module's globals block holding a plain {ptr, len} pair. The
// memory behind it belongs to a ListStore owned by the module, and is freed only when the store
// goes, so an address a script ever saw never points to freed memory. The natives below find a
// list by the ADDRESS of its place, refuse every address that is not a registered place, and take
// element sizes from the store, never from the caller.
#pragma once
#include "sema.hpp"
#include "store_context.hpp"
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace ember {

// One list (ksz == 0) or map (ksz != 0) place inside the globals block. A list place holds one {ptr, len} pair (16 bytes), a map
// place two (keys, then values: 32 bytes).
struct ListPlace {
    uint32_t off = 0;       // byte offset of the place in the globals block
    uint32_t esz = 0;       // element (value) size in bytes
    uint32_t ksz = 0;       // key size in bytes; 0 = a list
    std::string name;       // what messages call it, e.g. "trail" or "level.walls"
};

// Every list place of `prog`: a global of list type, a field of a global struct, an element of a
// global array, nested to any depth. `offsets` is the host's name -> offset map (globals key).
std::vector<ListPlace> list_places(const Program& prog,
                                   const std::unordered_map<std::string, uint32_t>& offsets,
                                   const StructLayoutTable& structs);

// Where blocks come from. Blocks are zeroed. The test allocator puts every block so that it ends at
// an unreadable page and never reuses a freed block's addresses.
struct ListBlockAllocator {
    virtual ~ListBlockAllocator() = default;
    virtual void* alloc(size_t bytes) = 0;
    virtual void release(void* p, size_t bytes) = 0;
};
ListBlockAllocator& list_default_allocator();
ListBlockAllocator& list_guard_allocator();   // POSIX only: guard pages (tests); falls back to the default elsewhere

// Faults for the tests (a control that must make a test fail). Only honoured when the library is
// built with EMBER_LIST_STORE_FAULTS; otherwise the setter does nothing.
enum ListFault : int {
    LF_None = 0,
    LF_FreeOldBlock = 1,     // growth frees the old block at once
    LF_HalfBlock = 2,        // a new block is made for half its capacity
    LF_LenTooLarge = 3,      // the push that fills a block exactly publishes a length one too large
    LF_InsertExtra = 4,      // insert moves one element too many
    LF_NoPlaceCheck = 5,     // the place check is off
    LF_QuotaReturnsZero = 6, // a failed native returns 0 instead of -1
    LF_ProbesFree = 7,       // maps: probes are not charged to the budget
    LF_MapGrowLoses = 8,     // maps: growth leaves the newest entry out of the index table
    LF_MapRemoveSwaps = 9,   // maps: remove fills the hole with the last entry instead of shifting
    LF_ClearReleases = 10,   // clear gives the memory back
};
void list_store_set_fault(int fault);
bool list_store_faults_compiled();

class ListStore {
public:
    // Registers [base, base + size). `quota`: what blocks are charged to; null = the quota of the
    // context that runs the native (desktop hosts), else the process default.
    ListStore(uint8_t* base, size_t size, std::vector<ListPlace> places,
              std::shared_ptr<StoreQuota> quota = nullptr, ListBlockAllocator* alloc = nullptr);
    ~ListStore();
    ListStore(const ListStore&) = delete;
    ListStore& operator=(const ListStore&) = delete;

    // The global operations, one per native. `place` is the address of a list place; every one
    // returns -1 (and raises a pending trap with the text) when it refuses.
    int64_t push(const uint8_t* place, int64_t plen);
    int64_t insert(const uint8_t* place, int64_t plen, int64_t i);
    int64_t pop(const uint8_t* place, int64_t plen);
    int64_t remove(const uint8_t* place, int64_t plen, int64_t i);
    int64_t remove_swap(const uint8_t* place, int64_t plen, int64_t i);
    int64_t set_len(const uint8_t* place, int64_t plen, int64_t n);
    int64_t reserve(const uint8_t* place, int64_t plen, int64_t n);

    // Maps (a place with ksz != 0): `key` is the key as an i64 (only its low ksz bytes count). find: the index of the key or -1,
    // silent. at: the same, but an unknown key raises the trap and returns -1. put: the index of the key, which is added (value zeroed)
    // when it is new; -1 on a refusal. remove: 0 (an unknown key is no error); -1 on a refusal. clear/reserve go through set_len/reserve.
    int64_t map_find(const uint8_t* place, int64_t plen, int64_t key);
    int64_t map_at(const uint8_t* place, int64_t plen, int64_t key);
    int64_t map_put(const uint8_t* place, int64_t plen, int64_t key);
    int64_t map_remove(const uint8_t* place, int64_t plen, int64_t key);

    // Statistics for tests.
    uint64_t block_allocations() const;     // blocks made so far
    uint64_t bytes_held() const;            // bytes of all blocks (old ones included)
    size_t place_count() const;

    // Hot swap: move the blocks of the kept place `old_off` of `old` to `new_off` of this store
    // (the new place's pair is rewritten). False when the element sizes differ.
    bool adopt(ListStore& old, uint32_t old_off, uint32_t new_off);

    // The store whose range holds `p`, or null. Thread-safe.
    static ListStore* find(const void* p);

    struct Impl;
private:
    std::unique_ptr<Impl> impl_;
};

// Registers __ember_list_push, _insert, _pop, _remove, _remove_swap, _set_len and _reserve, and the maps' __ember_map_find, _at, _put
// and _remove. The set_len and reserve natives take a map place too.
void register_list_natives(std::unordered_map<std::string, NativeSig>& natives);
// True when `name` is one of them.
bool is_list_native(const std::string& name);

}  // namespace ember
