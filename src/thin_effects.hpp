// thin_effects.hpp — the public exhaustive operation-effect model for Thin IR.
//
// This is the reference side-effect classification for Thin IR: what one
// instruction reads, writes, traps on, or lets escape. New passes should
// consult it on the REAL instruction (`classify_thin_effects(in)` +
// `removable_if_result_dead(in, desc)`).
//
// What the built-in passes actually use (do not assume more): the shipped
// DCE, ConstProp dead sweep and CSE gate removal on an OP-LEVEL probe
// (`is_pure(op)` in extensions/opt/ext_opt.cpp classifies a canonical
// instruction with no frame_off, no operands and no args). That probe does
// NOT see per-instruction implicit spill-home writes or the read/write
// intervals below. Their slot liveness comes from ext_opt.cpp's own
// read-slot / alias tables (compute_read_slots, instr_reads_off,
// is_frame_alias_barrier, frame_address_taken), which must be kept in step
// with this model by hand. `removable_if_result_dead` is the stricter
// predicate and is currently consulted only by tests and new passes.
//
// Design ref: docs/planning/plan_POLYMORPHIC_CODE_ENGINE.md §6.2.
//
// The model is exhaustive over the current ThinOp set:
//   - pure arithmetic / moves / casts / compares (no memory effect);
//   - implicit producer frame-home writes (a producer pins its result to
//     meta.frame_off — an implicit frame write that DCE/const-prop must
//     honor);
//   - explicit frame stores/loads (StoreFrame/LoadFrame);
//   - global loads/stores (LoadGlobal/StoreGlobal);
//   - indirect / computed-address memory (StoreAddr, FieldAddr/IndexAddr
//     address computations, CopyBytes source/dest ranges);
//   - calls (conservatively effectful until purity is explicit ABI metadata);
//   - traps / guards (BoundsCheck, DivOverflowCheck, DepthCheck, BudgetCheck,
//     CallTargetGuard — may trap, never removable by a dead-result rule);
//   - aggregate initialization (StructLitInit/ArrayLitInit — frame writes);
//   - StringDecrypt (writes a decrypted-data temp buffer + a slice result
//     slot, and reads encrypted rodata);
//   - escaped addresses (a frame address computed by FieldAddr/IndexAddr/
//     MakeSlice is published: later computed loads, slices and calls reach the
//     storage without naming a slot, so the producer records a conservative
//     Frame READ of [base, 0) — element storage grows upward from the base.
//     IndexAddr/MakeSlice frame_off is the lea BASE, never a spill home, so
//     neither records an implicit spill write).
//
// Static flags alone NEVER authorize removal. `removable_if_result_dead()`
// is the reference dead-result predicate: it combines the descriptor with the
// instruction's own shape to decide whether dropping the instruction (when its
// dst VReg is unused) preserves every observable effect. A side-effecting
// instruction is never removable, even if its dst is unused. (The shipped
// DCE/CSE use the coarser op-level gate described above.)

#pragma once

#include "thin_ir.hpp"          // ThinInstr, ThinOp, ThinMeta, Type
#include "x64_emitter.hpp"      // AbsFixup::Kind (reloc base kind)

#include <cstdint>
#include <vector>

namespace ember {

// One effect flag. `EffectFlags` is the bitset formed by OR-ing these. The
// numeric values are powers of two so they compose as a bitmask; they are NOT
// serialized (the descriptor is a compile-time analysis artifact, never
// persisted).
enum class ThinEffectFlag : uint32_t {
    None              = 0,
    ReadsFrame        = 1u << 0,   // reads an rbp-relative frame slot
    WritesFrame       = 1u << 1,   // writes an rbp-relative frame slot
    ReadsGlobal       = 1u << 2,   // reads the globals block
    WritesGlobal      = 1u << 3,   // writes the globals block
    ReadsIndirect     = 1u << 4,   // reads through a computed/unknown address
    WritesIndirect    = 1u << 5,   // writes through a computed/unknown address
    CallsUnknown      = 1u << 6,   // may call an unknown callee (call barrier)
    MayTrap           = 1u << 7,   // may trap / abort execution
    WritesTemp        = 1u << 8,   // writes a temporary buffer (StringDecrypt)
    ImplicitSpillWrite= 1u << 9,   // producer pins result to frame_off (implicit write)
    EscapesAddress    = 1u << 10,  // produces an address that may escape to unknown memory
};

// A bitset of ThinEffectFlag values. OR-composes; tests with `has(flag)`.
struct EffectFlags {
    uint32_t bits = 0;
    EffectFlags() = default;
    explicit EffectFlags(uint32_t b) : bits(b) {}
    EffectFlags(ThinEffectFlag f) : bits(static_cast<uint32_t>(f)) {}
    EffectFlags& operator|=(EffectFlags o) { bits |= o.bits; return *this; }
    friend EffectFlags operator|(EffectFlags a, EffectFlags b) { return EffectFlags{a.bits | b.bits}; }
    bool has(ThinEffectFlag f) const { return (bits & static_cast<uint32_t>(f)) != 0; }
    bool none() const { return bits == 0; }
    bool any() const { return bits != 0; }
};

// Which address space a byte interval refers to. `Unknown` covers computed
// addresses (StoreAddr [src2+off], indirect loads/stores through a register)
// and any access whose exact space cannot be proven at classification time.
enum class MemorySpace : uint8_t {
    Frame,      // rbp-relative slot (meta.frame_off / field_off / data_temp_off)
    Global,     // the module globals block (base_kind == GlobalsBase)
    Rodata,     // function-local rodata (ConstStringRef / StringDecrypt source)
    Unknown,    // computed / indirect / escaped address
};

// A byte interval touched by a read or write. `begin` is rbp-relative for
// Frame space, a globals-block offset for Global, a rodata offset for Rodata,
// and 0 + unknown=true for Unknown. `size` is the byte count; `unknown=true`
// means the interval's begin/size cannot be pinned (the access is through a
// computed address) and the descriptor's `aliases_unknown_memory` is also set.
struct ByteInterval {
    MemorySpace space = MemorySpace::Unknown;
    int64_t begin = 0;
    uint64_t size = 0;
    bool unknown = false;
};

// The full effect descriptor for one instruction. `reads` and `writes` carry
// the exact/overlapping byte intervals the instruction touches (frame slots,
// globals, rodata, copy ranges, string-decrypt buffers). `flags` is the
// composable bitmask. `aliases_unknown_memory` is set when any access is
// through a computed/escaped address (so a caller's exact-offset frame-slot
// map must be flushed).
struct ThinEffectDescriptor {
    EffectFlags flags;
    std::vector<ByteInterval> reads;
    std::vector<ByteInterval> writes;
    bool aliases_unknown_memory = false;
};

// Classify the effects of one ThinInstr. Custom passes should consult this
// instead of re-deriving a private side-effect table (the built-in passes'
// op-level use is described at the top of this file). Classification is
// conservative —
// when an access cannot be pinned to a known space, it is reported as
// Unknown + aliases_unknown_memory.
ThinEffectDescriptor classify_thin_effects(const ThinInstr& in);

// The dead-result predicate. Returns true ONLY when dropping `in` (because its
// dst VReg is unused) preserves every observable effect: the instruction must
// be free of reads/writes/calls/traps/escapes/implicit-spill-writes, and its
// dst must be a real removable producer (dst != 0). A side-effecting
// instruction is never removable even if its dst is unused. `desc` should be
// the result of `classify_thin_effects(in)`; passing a mismatched descriptor
// is treated conservatively (removable only if both the instruction shape and
// the descriptor agree the instruction is effect-free).
//
// Note: StoreFrame is handled by the caller's dead-STORE analysis (it has no
// dst VReg and is removable only when its slot is provably dead). This
// predicate returns false for StoreFrame.
bool removable_if_result_dead(const ThinInstr& in, const ThinEffectDescriptor& desc);

// Does `in` define a two-word pair result (slice {ptr,len} or lambda
// {slot,env}) that occupies dst AND dst+1? (dst+1 has no defining instruction
// of its own; a consumer that names dst reads both words.)
bool thin_defines_pair(const ThinInstr& in);

// Does `in` leave its result ONLY in scratch registers (no frame home)? The
// emitters keep an IndexAddr / MakeSlice result register-only (their frame_off
// is a lea BASE, never a home) and likewise a FieldAddr or pair result with
// frame_off == 0; every other producer the lowerer emits is frame-homed
// (thin_lower's is_plain_scalar_dst), so a scalar with frame_off == 0 only
// appears in hand-built IR and is not reported. A register-only value must not
// be read across a block boundary or after its live range is extended
// (ThinIRMutation::split_block, StoreToLoadForward, CopyProp and the checked-
// execution semantic checks all use this one rule).
bool thin_result_is_register_only(const ThinInstr& in);

// ─── Frame-cap accounting for passes (THIN_MAX_FRAME_BYTES, thin_ir.hpp) ───
//
// THIN_MAX_FRAME_BYTES bounds the FINAL emitted frame of one function on every
// backend. A pass that grows the frame (ThinIRMutation allocations, LSR's
// private cells) must keep the frame it publishes under it, leaving room for
// the value homes the emitters are known to add below the lowered frame.

// The frame_size a pass publishes when its deepest frame byte is `depth`
// bytes below rbp/x29: the lowering's +16 reserve, rounded up to 16
// (ThinIRMutation::commit and LSR both use this rule).
int64_t thin_published_frame_for_depth(int64_t depth);

// The value homes the emitters are known to add below the lowered frame: 16
// bytes per MakeSlice result and per pair (slice/lambda) producer without a
// frame home (the same rule thin_lower's frame cap counts, R3), plus
// thin_estimated_private_homes(f). An estimate (no struct-layout table here);
// THIN_PASS_BACKEND_FRAME_RESERVE and the emitters' own final cap check stay
// the backstop.
int64_t thin_known_emitter_homes(const ThinFunction& f);

// R3 / RV13: the PRIVATE 8/16-byte homes emit_arm64's plan_frame (and
// emit_x64) adds (F121): for each value homed at meta.frame_off (an ordinary
// LoadFrame keeps its value in the variable's slot; other producers pin their
// result there) that a direct frame write by another instruction overlaps
// while the value is still live (between its def and its last same-block
// read, or anywhere when it is read in another block), plus an 8-byte home
// for a register-only scalar not consumed by the very next instruction.
// Rounded up to 16.
int64_t thin_estimated_private_homes(const ThinFunction& f);

// R3 / RV13: the private-home bytes (as thin_estimated_private_homes counts
// them) that splitting block `block_index` (a vector index) before
// instruction `at` would ADD: a homed value defined before `at` and read at
// or after it becomes a cross-block value, which the emitters give a private
// home as soon as ANY other instruction of the function writes its home.
int64_t thin_split_private_home_cost(const ThinFunction& f, size_t block_index, size_t at);

// Headroom a pass leaves below the cap for what the backends add after the
// passes beyond the known value homes: the x86 register allocator's
// callee-saved save slots and a few emitter-private scalar homes (F22 /
// F121). An empirical margin, not a derived bound: without it a pass filled
// the frame to exactly THIN_MAX_FRAME_BYTES and emit_x64 then refused a
// function that compiles without passes; with it both measured shapes
// compile on x86 and arm64. The emitters' own final check stays the backstop.
inline constexpr int64_t THIN_PASS_BACKEND_FRAME_RESERVE = 256;

// The deepest frame depth a pass may use in `f`: the largest depth whose
// published frame plus the known emitter homes and the backend reserve stays
// within THIN_MAX_FRAME_BYTES (negative when even the current frame leaves no
// room). A pass that would go deeper must stop (or skip the site).
int64_t thin_max_pass_frame_depth(const ThinFunction& f);

// The bytes of the frame `in` names and writes, each range [lo, hi) (`by`: the value written there is this register's own). The
// result of a call that returns an aggregate counts with its first eight bytes only.
struct ThinFrameWrite { int64_t lo, hi; VReg by; };
void thin_frame_writes(const ThinInstr& in, std::vector<ThinFrameWrite>& out);
// Where the register `in` defines lives in the frame, if it does: the variable an ordinary LoadFrame reads, or the place its
// producer writes it to.
bool thin_value_home(const ThinInstr& in, int64_t* lo, int64_t* hi);

// Verify the CFG-aware GC root-home invariant (follow-up (i)): no ordinary
// LoadFrame (src1 == 0) of a GC-root slot (in f.frame.gc_ptr_frame_offs) has a
// use reachable along a CFG path that writes that slot without redefining the
// vreg. Uses forward bitset dataflow over the CFG so a write on one branch and
// a use on a disjoint branch do not trigger a false positive. Returns true when
// valid; on failure writes a concise diagnostic to `err` (if non-null) and
// returns false.
bool verify_gc_roothome_cfg(const ThinFunction& f, std::string* err = nullptr);

} // namespace ember
