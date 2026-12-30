// GA-DIAG-04: debug-only runtime trap locations.
//
// Under --debug (CodeGenCtx::debug_trap_locs) every emitter records one
// pc -> (line, col) table per function (FnDebugLocs). The tables of all live
// JIT functions are kept in a process registry keyed by code address. A trap
// site then calls ember_debug_trap_capture (emitted ONLY under the flag, just
// before the unchanged trap-stub sequence): it maps the return address to the
// trapping function and line, walks the rbp frame chain through registered JIT
// frames for a short backtrace and stores the result in
// context_t::last_trap_loc. The stub, the host and the release output are not
// touched. The interpreter fills the same struct (thin_interp.cpp).
#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include "context.hpp"
#include "source_map.hpp"

namespace ember {

struct DebugLocEntry { uint32_t off, line, col; };

// pc -> source position of one function's emitted code (offsets are relative to
// the function's first byte). Entries are strictly increasing in `off`.
struct FnDebugLocs {
    std::string fn;
    std::vector<DebugLocEntry> entries;
    std::shared_ptr<const SourceMap> smap;   // null: "<script>"

    // Record that code emitted from `off` on belongs to line:col. line == 0 is
    // ignored (the previous location carries forward); a repeat of the last
    // location is ignored; a note at the same offset as the last entry replaces it.
    void note(uint32_t off, uint32_t line, uint32_t col);
    // The last entry with e.off <= off (entries[0] for a prologue offset before
    // the first one). False only when the table is empty.
    bool lookup(uint32_t off, uint32_t& line, uint32_t& col) const;
};

// ---- process registry of live JIT code ranges ----
void debug_locs_register(const void* code, size_t size, std::shared_ptr<const FnDebugLocs> t);
void debug_locs_unregister(const void* code);   // relaxed atomic load when nothing is registered
size_t debug_locs_count();                      // live registered code ranges (a leak check for tests)
// The table whose [code, code+size) holds `pc`; *off = pc - code.
std::shared_ptr<const FnDebugLocs> debug_locs_find(const void* pc, uint32_t* off);

// ---- capture entry points the emitters call ----
enum class TrapCaptureAbi { Native, Win64 };
// Operand encoding for debug trap capture (GA-DIAG-04).
// None / Pair keep the original 0-arg and 2-arg capture entry points so
// existing call sites keep identical codegen.
enum class TrapOpMode : uint8_t {
    None = 0,
    Pair = 1,          // 2 signed operands: (op0, op1)
    PairUnsigned = 2,  // 2 unsigned operands: (op0, op1)
    Single = 3,        // 1 signed operand: (op0)
    Triple = 4,        // 3 signed operands: (op0, op1, op2) — sub-slice lo, hi, len
};
inline bool trap_op_mode_is_ex(TrapOpMode m) {
    return m == TrapOpMode::PairUnsigned || m == TrapOpMode::Single || m == TrapOpMode::Triple;
}
// The function to `call`: (context_t*, void* fp) or, with_ops,
// (context_t*, void* fp, int64_t op0, int64_t op1), in the given ABI.
// nullptr when unsupported (WASM / no such ABI on this host): emitters then emit nothing.
const void* debug_trap_capture_fn(TrapCaptureAbi abi, bool with_ops);
// Extended entry point for PairUnsigned, Single, and Triple:
// (context_t*, void* fp, int64_t op0, int64_t op1, int64_t op2, uint64_t mode).
const void* debug_trap_capture_ex_fn(TrapCaptureAbi abi);

// ---- report ----
TrapFrame make_trap_frame(const FnDebugLocs& t, uint32_t line, uint32_t col);
TrapFrame make_trap_frame(const SourceMap* smap, const std::string& fn, uint32_t line, uint32_t col);
// "<detail> (<reason>)" without a location; with one:
// "<file>:<line>:<col> in <fn>: <detail> (<reason>)<ops>".
std::string format_trap_message(const std::string& detail, TrapReason reason, const TrapLocation& loc);
// "<detail> (<reason>)", but a detail that already starts with the reason's own words (an assert's
// "assertion failed: text") is not followed by the same words again.
std::string trap_detail_with_reason(const std::string& detail, TrapReason reason);
// One "called from <file>:<line>:<col> in <fn>" per caller (+ an omitted-frames line).
std::vector<std::string> format_trap_callers(const TrapLocation& loc);

} // namespace ember
