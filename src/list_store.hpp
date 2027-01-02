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
    uint32_t text = 0;      // maps: bit 1 = the keys are texts (the core has a third pair `b`, the letters); bit 2 = the values are texts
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
    // The store found no memory for something of its own (the note about an old block, a text that has to go aside): as if alloc had said so. A host
    // that tells "the machine has no memory" from "the program asked for too much" has to know.
    virtual void none_left() {}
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
    LF_TextFree = 11,        // text maps: the work of hashing, comparing and storing letters is not charged
    LF_TextHashEq = 12,      // text maps: an equal hash and length are taken for equal letters
    LF_TextMoveStale = 13,   // text maps: moving the letters leaves the old positions in the entries
    LF_TextNoAside = 14,     // text maps: the key is not copied aside before the letters move
    LF_TextAdoptForgets = 15,// text maps: adopt leaves the letters behind
    LF_TextNoSpare = 16,     // text maps: the second block is never used (a full block always grows)
    LF_TextValLive = 17,     // text values: the letters of a replaced or removed value are never counted free (the memory grows)
    LF_TextValMoveStale = 18,// text values: moving the letters leaves the old positions in the value entries
    LF_TextValInPlace = 19,  // text values: a value that fits is written over the old letters (a text read before changes)
    LF_TextSigned = 21,      // the order of two texts takes bytes above 127 for negative ones
    LF_TextValNoAside = 20,  // text values: a text that lies in the second block is not copied aside before the letters move into it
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

    // Maps with text keys (a place with text bit 1; ksz is 16: {start, end, hash} of the letters in the place's own block). The key is
    // (pointer, length) of a text. text_find: the index or -1, silent (a key longer than 255 bytes is simply not there). text_at: the same,
    // an unknown key raises the trap. text_put: the index, the key is copied into the map when new; a key of more than 255 bytes is
    // refused. text_remove: 0 (an unknown key is no error). text_found: the index the last text_find (or put) of this place gave.
    // The price is in the plan: (4 * slots + bytes hashed + bytes compared) / 16 units.
    int64_t text_find(const uint8_t* place, int64_t plen, const uint8_t* key, int64_t n);
    int64_t text_at(const uint8_t* place, int64_t plen, const uint8_t* key, int64_t n);
    int64_t text_put(const uint8_t* place, int64_t plen, const uint8_t* key, int64_t n);
    int64_t text_remove(const uint8_t* place, int64_t plen, const uint8_t* key, int64_t n);
    int64_t text_found(const uint8_t* place, int64_t plen);
    // Maps whose values are texts (a place with text bit 2; esz is 8: {start, end} of the letters in the place's own block, {0, 0} the empty
    // text; a new entry starts empty). text_set: value `idx` becomes a copy of the text, which may lie anywhere (also in this map's own
    // letters); the map owns the copy, the old letters count as free and stay where they lie, so a text read before keeps its letters
    // until `clear` or two moves of the block. text_set_found: the same for the index the last find, at or put of this place gave. The
    // price is n / 16 units for n letters, and the moves of the letters the same as for keys. A text over 2^31 - 1 bytes is refused.
    int64_t text_set(const uint8_t* place, int64_t plen, int64_t idx, const uint8_t* text, int64_t n);
    int64_t text_set_found(const uint8_t* place, int64_t plen, const uint8_t* text, int64_t n);
    // Equality of the letters of two texts: 1 or 0, charged n / 16 units when the lengths agree.
    static int64_t text_eq(const uint8_t* a, int64_t an, const uint8_t* b, int64_t bn);
    // Order of two texts, as in a dictionary of bytes: -1, 0 or 1 by the first byte that differs (0 to 255, never signed); when one text is the
    // beginning of the other the shorter one comes first. Charged min(an, bn) / 16 units.
    static int64_t text_cmp(const uint8_t* a, int64_t an, const uint8_t* b, int64_t bn);
    static constexpr int64_t kMaxTextKey = 255;

    // What a tool may read of the place at byte offset `off` (the debugger's --watch): the memory the store published, when the pair in the
    // globals block is still the one the store wrote. False for a place that is unknown, was changed by the host, or has no memory yet
    // (`len` is then 0 and the pointers are null). Nothing is raised, nothing is charged. The memory stays valid until the store goes.
    struct View {
        const uint8_t* keys = nullptr;      // maps: the key entries (ksz bytes each; a text key is {start, end, hash})
        const uint8_t* values = nullptr;    // the values (esz bytes each), or the elements of a list
        const uint8_t* letters = nullptr;   // maps with text keys or text values: the letters
        int64_t len = 0;
        int64_t letters_len = 0;
        uint32_t esz = 0, ksz = 0, text = 0;
    };
    bool view(uint32_t off, View* out) const;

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
// and _remove (and, for text keys and values, the _text natives, __ember_map_found and __ember_map_set_text). The set_len and reserve natives take a map place too.
void register_list_natives(std::unordered_map<std::string, NativeSig>& natives);
// True when `name` is one of them.
bool is_list_native(const std::string& name);

}  // namespace ember
