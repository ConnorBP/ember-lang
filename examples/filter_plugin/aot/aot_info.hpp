// aot_info.hpp - the table that the generator (ember_aot.cpp) writes for one Ember filter script, and the
// instance type that runs the generated, position-independent machine code.
//
// The generated code holds no addresses. Every address the emitter would have baked in (globals, dispatch
// table, natives, trap handler) is a load from a small table that sits right behind the context_t the code
// is called with. Each instance owns its context, table and globals; all instances share the code.
#pragma once

#include <cstddef>
#include <cstdint>

namespace ember { struct context_t; }
namespace ember::ext_audio { struct AudioContext; }

namespace fp::aot {

struct Param {
    unsigned id;
    const char* name;
    const char* units;
    float lo, hi, def;
};

struct FilterInfo {
    const char* name;                 // script name, e.g. "howl"
    const unsigned char* code;        // read-only, executable, linked like any other code
    std::size_t code_size;
    std::size_t table_offset;         // sizeof(context_t) rounded up to 8: where the table starts
    std::size_t slot_count;           // dispatch entries
    const std::uint32_t* slot_offset; // per dispatch slot: byte offset of the function inside `code`
    std::size_t native_count;
    const char* const* natives;       // native names, table entry 3 + i
    const unsigned char* globals;     // start values of the script's globals
    std::size_t globals_size;
    int slot_f32, slot_f64, slot_latency, slot_tail;   // -1 when the script has none
    std::size_t param_count;
    const Param* params;              // by id order, as @param lines in the script
    std::uint64_t code_hash;          // FNV-1a of `code`, for the cross-processor report
    std::size_t trap_sites;           // statistics
    std::size_t patched_sites;
    const char* source;               // the script as the window shows it (our header, no maker names; see ember_aot.cpp)
    std::size_t source_size;
};

// One running copy of a filter. Create and destroy on a non-audio thread; process() never allocates.
class Instance {
public:
    explicit Instance(const FilterInfo& info);
    ~Instance();
    Instance(const Instance&) = delete;
    Instance& operator=(const Instance&) = delete;

    bool ok() const noexcept { return ctx_ != nullptr; }
    // Run process_f32 / process_f64 for one block. False when the script trapped (the instance must be reset).
    bool process32(ember::ext_audio::AudioContext& c, std::int64_t frames, std::int64_t budget) noexcept;
    bool process64(ember::ext_audio::AudioContext& c, std::int64_t frames, std::int64_t budget) noexcept;
    std::int64_t latency() noexcept;     // get_latency(), or 0
    void reset() noexcept;               // back to the start values of the globals
    int lastTrap() const noexcept;
    const FilterInfo& info() const noexcept { return *info_; }
    void trusted() noexcept { trusted_ = true; }   // a program of our own (Hearthbox's generator) that hands in its own buffer, not an audio context

private:
    bool call(int slot, std::int64_t a, std::int64_t b, std::int64_t budget, std::int64_t* result) noexcept;
    const FilterInfo* info_;
    unsigned char* mem_ {nullptr};     // context_t + table, aligned
    void* mem_raw_ {nullptr};
    ember::context_t* ctx_ {nullptr};
    unsigned char* globals_ {nullptr};
    void** dispatch_ {nullptr};
    bool trusted_ {false};
};

// The four built-in filters, in the order the plugin lists them.
const FilterInfo* const* builtinFilters(std::size_t* count) noexcept;

} // namespace fp::aot
