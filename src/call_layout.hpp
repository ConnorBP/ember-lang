// call_layout.hpp -- the word layout of a script call, as a number.
//
// The ThinIR interpreter checks every script call (K1): the call site's word
// kinds (count, class of each word, slice element / struct identity, struct
// return shape, lambda-body-ness) must equal the callee's. The native JITs
// check the same thing at an indirect call with one 32-bit compare:
//
//   * every distinct layout gets a number from a FnLayoutTable (an interner:
//     equal numbers mean equal layouts, different layouts never share one --
//     nothing is hashed or truncated);
//   * the table keeps one number per dispatch slot, filled when the host
//     loads (or hot-swaps) a function;
//   * the call site compares that number with the one it was compiled for.
//
// Slot number 0 means "no layout recorded" and never equals a call site's.
// This file mirrors the interpreter's K1 classification (thin_interp.cpp:
// push_param_words / call_words_match / call_rets_match); the two must stay
// in step (console/tests/jit_call_layout_test.cpp runs matching and mismatching calls on both).
#pragma once
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>
#include "sema.hpp"       // StructLayoutTable
#include "thin_ir.hpp"

namespace ember {

class FnLayoutTable {
public:
    // `slot_count` slots, all 0 (unknown). The slot array never moves after
    // construction: its address is baked into emitted code.
    explicit FnLayoutTable(size_t slot_count) : slots_(slot_count, 0) {}

    // The number of a layout key (assigned on first sight, from 1).
    uint32_t intern(const std::string& key);
    // Every function of the module is recorded: from now on a key that no function has gets one and the same number, which no slot holds (such
    // a call never matches, whatever the layout it was compiled for). So the numbers in the code do not depend on the order in which the
    // functions are emitted, and several threads may emit at once. set_slot(slot, number) with a key interned before stays possible.
    void freeze();
    // Record the layout of the function now installed in `slot`.
    void set_slot(size_t slot, uint32_t number) { if (slot < slots_.size()) slots_[slot] = number; }
    void set_slot(size_t slot, const ThinFunction& callee, const StructLayoutTable* structs) {
        set_slot(slot, intern(callee_layout_key(callee, structs)));
    }
    size_t slot_count() const { return slots_.size(); }
    uint32_t slot(size_t i) const { return i < slots_.size() ? slots_[i] : 0; }
    // Address of the slot array (for CodeGenCtx::fn_layout_base).
    int64_t base() const { return int64_t(reinterpret_cast<intptr_t>(slots_.data())); }

    // The layout key of a callee (its declared parameters and return).
    static std::string callee_layout_key(const ThinFunction& callee, const StructLayoutTable* structs);
    // The layout key a call instruction (CallScript / CallIndirect) expects.
    // `caller_lambda`: the handle operand's type is a lambda value.
    static std::string call_layout_key(const ThinInstr& call, bool caller_lambda,
                                       const StructLayoutTable* structs);

private:
    std::vector<uint32_t> slots_;
    std::mutex mu_;
    std::unordered_map<std::string, uint32_t> ids_;
    uint32_t next_ = 1;
    bool frozen_ = false;
};

}  // namespace ember
