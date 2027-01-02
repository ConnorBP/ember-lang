#pragma once
// The memory check of loaded IR (GA-SAFE-07): what em_loader asks of every function of a v5/v6 module after
// validate_thin_function and before any executable page exists. thin_ir_memory.cpp says how it works.
#include "thin_ir.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>

namespace ember {

// What one function has to know of the others.
struct ThinModuleFacts {
    // Each offset of the globals block that some function reads or writes as a slice, with the size of its elements.
    std::map<int64_t, uint64_t> slice_globals;
    // The functions (by slot) that may be handed to a native that calls them back: whatever it passes, they trust none of it, because
    // every parameter is a plain number and the result is one, too.
    std::set<int64_t> plain_functions;
    // Does this native only read the slices it is given? (empty: none does)
    std::function<bool(const std::string&)> native_reads_only;
};

// Adds the slice globals `f` uses, and its slot when it is a plain function. False (and *err) when it uses one differently from a function added before.
bool add_module_facts(const ThinFunction& f, ThinModuleFacts& facts, std::string* err);

// Is every memory access of `f` shown to stay inside its frame, the globals block, a slice it was given or made, or the place for its
// result? Everything the check cannot follow is refused. Assumes validate_thin_function has accepted `f`.
// global_size: the size of the globals block (IR_GLOBALS_UNCHECKED: unknown).
bool verify_thin_ir_memory(const ThinFunction& f, const ThinModuleFacts& facts, std::string* err, uint64_t global_size,
                           bool save_slot_rules = true);

} // namespace ember
