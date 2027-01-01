// thin_interp.cpp — WASM W0: the ThinIR interpreter loop.
//
// Walks a lowered ThinFunction (src/thin_ir.hpp) and executes it in C++,
// producing the SAME values emit_arm64 (src/thin_emit_arm64.cpp) would. This
// is the WASM backend (WASM has no JIT). See thin_interp.hpp for the design.
//
// The interpreter is ADDITIVE: it does not modify any existing src/ file. The
// JIT path (emit_arm64 / emit_x64 / the tree-walker) is untouched. Built
// natively first (macOS ARM64) + validated against emit_arm64; Emscripten/
// wasi-sdk comes in W1.
//
// SEMANTICS MIRROR emit_arm64. Every ThinOp case below has a corresponding
// emit_arm64 case (src/thin_emit_arm64.cpp's emit_instr switch). When in
// doubt, the interpreter's result matches the JIT's. Key reference points:
//   - VReg model: load_int_vreg / pin_int_dst / record_dst_x9 (emit_arm64)
//   - Frame access: frame_load64 / frame_store64 / load_elem_x9 / store_x9_elem
//   - Normalize: normalize_x9 (sign/zero-extend to the type's int width)
//   - Calls: marshal_call_args + emit_script_call / emit_native_call /
//     emit_indirect_call / emit_cross_module_call
//   - Guards: emit_depth_check / emit_budget_check / emit_call_target_guard
//   - Try/catch: TryCatch / CatchCleanup / CatchEntry / Throw
//   - GC: emit_gc_frame_record_prologue / emit_gc_frame_record_epilogue
#include "thin_interp.hpp"
#include "thin_interp_bc.hpp"
#include "thin_interp_stats.hpp"   // (empty unless EMBER_INTERP_STATS)
#include "native_call_generic.hpp"
#include "trap_locs.hpp"    // GA-DIAG-04: make_trap_frame
#include "checked_arith.hpp"
#include "num_convert.hpp"
#include "ast.hpp"          // Type, Prim, type_i64, make_slice, ...
#include "gc_roots.hpp"     // gc::GcFrameRecord, GcFrameMap

#include <cassert>
#include <cmath>            // std::fmod, std::isnan
#include <cstring>          // memcpy, memmove
#include <cstdint>
#include <cstdio>
#include <cstdlib>         // std::getenv
#include <unordered_map>
#include <type_traits>
#include <utility>
#include <vector>
#include <exception>
#include <string>
#include <memory>
#include <mutex>
#include <new>

namespace ember {

namespace {

// ─── trap policy (swappable for -fno-exceptions in W1) ───
// Native build: C++ exceptions. WASM build will swap to setjmp/longjmp or
// error-code return via these macros without touching the loop.
#define EMBER_INTERP_TRAP_THROW(reason, detail) \
    throw InterpTrap((reason), (detail))

// ─── helpers (mirrors of emit_arm64's file-scope helpers) ───

static int int_bits(const Type* t) {
    if (!t) return 64;
    switch (t->prim) {
    case Prim::Bool: case Prim::I8: case Prim::U8: return 8;
    case Prim::I16: case Prim::U16: return 16;
    case Prim::I32: case Prim::U32: return 32;
    default: return 64;
    }
}

// TC5 / F32: a by-value script struct is ALWAYS prim == Void (not a slice /
// lambda / fn handle / fixed array). An opaque host handle is prim == I64
// with a struct_name, and must never take the by-value convention or a
// layout's size just because a layout of the same name exists: place_params
// would dereference the (script-chosen) handle word as a struct pointer and
// memcpy the layout's size from it (an arbitrary host read; a non-pointer
// handle crashed the host). Same predicate as thin_lower.cpp's
// is_struct_value_type, thin_emit_arm64.cpp's is_byvalue_struct_type and
// thin_emit.cpp's is_registered_struct; it matters for .em-deserialized IR,
// whose types the loader builds.
static bool is_byvalue_struct_type(const Type* t) {
    return t && t->prim == Prim::Void && !t->struct_name.empty() && !t->is_slice &&
           !t->is_lambda && !t->is_fn_handle && t->array_len == 0;
}
static bool is_registered_struct(const Type* t, const StructLayoutTable* structs) {
    return is_byvalue_struct_type(t) && structs && structs->count(t->struct_name) != 0;
}

// Byte size of a value type (mirrors emit_arm64's value_bytes / codegen's
// value_bytes). Used for struct/array element widths + struct-by-value copy.
static int32_t value_bytes(const Type* t, const StructLayoutTable* structs) {
    if (!t) return 8;
    if (t->is_slice || t->is_lambda) return 16;
    if (t->array_len > 0)
        return int32_t(t->array_len) * value_bytes(t->elem.get(), structs);
    if (is_byvalue_struct_type(t) && structs) {
        auto it = structs->find(t->struct_name);
        if (it != structs->end()) return it->second.size;
    }
    switch (t->prim) {
    case Prim::Bool: case Prim::I8: case Prim::U8: return 1;
    case Prim::I16: case Prim::U16: return 2;
    case Prim::I32: case Prim::U32: case Prim::F32: return 4;
    default: return 8;
    }
}

// Sign-extend a value of `bits` width to int64_t (mirrors normalize_x9 signed).
// The input may have garbage in the high bits (e.g. a frame load that read 8
// bytes but the field is only 4 wide), so we MUST mask to `bits` first, then
// sign-extend — exactly what emit_arm64's normalize_x9 does via
// (lsl (64-bits); asr (64-bits)).
static int64_t sign_extend(int64_t v, int bits) {
    if (bits >= 64) return v;
    uint64_t mask = (uint64_t(1) << bits) - 1;
    int64_t masked = int64_t(uint64_t(v) & mask);
    int64_t m = int64_t(1) << (bits - 1);
    return (masked ^ m) - m;
}
// Zero-extend a value of `bits` width to uint64_t (mirrors normalize_x9 unsigned).
// Masks to `bits` first (the high bits may be non-zero from a wide frame read).
static uint64_t zero_extend(int64_t v, int bits) {
    if (bits >= 64) return uint64_t(v);
    return uint64_t(v) & ((uint64_t(1) << bits) - 1);
}

// Normalize an int64_t to the type's int width (mirrors normalize_x9).
// Signed -> sign-extend; unsigned -> zero-extend; 64-bit/non-int -> no-op.
// A plain bool is a 1-byte value: zero-extend its low byte (K3-N2, as the
// ARM64 emitter's normalize_x9 does). An 8-byte frame read of a packed bool
// struct field otherwise pulled the neighbouring fields' bytes into the
// bool, so `if (s.f)` / `s.f == true` / `!s.f` disagreed with the stored value.
static bool is_plain_bool(const Type* t) {
    return t && t->prim == Prim::Bool && !t->is_slice && !t->is_lambda &&
           t->array_len == 0 && t->struct_name.empty() && !t->is_fn_handle;
}
// Type::is_int() and friends live in another file and cost a call each: the switch below is the same decision made on the
// type's own fields, so the hot path (every register write and read) stays inline.
static inline int64_t normalize_int(int64_t v, const Type* t) {
    if (!t) return v;
    int bits;
    bool is_unsigned;
    switch (t->prim) {
    case Prim::I8:  bits = 8;  is_unsigned = false; break;
    case Prim::I16: bits = 16; is_unsigned = false; break;
    case Prim::I32: bits = 32; is_unsigned = false; break;
    case Prim::U8:  bits = 8;  is_unsigned = true;  break;
    case Prim::U16: bits = 16; is_unsigned = true;  break;
    case Prim::U32: bits = 32; is_unsigned = true;  break;
    case Prim::Bool:
        if (is_plain_bool(t)) return int64_t(uint64_t(v) & 0xFF);
        return v;
    default: return v;   // 64-bit integers, floats, void: nothing to narrow
    }
    if (t->is_fn_handle || t->is_slice || t->is_lambda || t->array_len != 0 || !t->struct_name.empty()) return v;
    return is_unsigned ? int64_t(zero_extend(v, bits)) : sign_extend(v, bits);
}

// ─── the interpreter frame + vreg state ───
// Per-thread bump arena for one interpreter invocation's blocks (the frame and
// the two dense VReg tables). Blocks are handed out zeroed and released in
// LIFO order by the owning InterpCtx (its destructor rewinds to the mark taken
// on entry, also while a trap unwinds). Chunks never move, so a pointer into a
// live block stays valid across nested calls; they are kept for reuse, so a
// call does not allocate once the thread has reached its deepest recursion.
struct InterpArena {
    struct Chunk { std::unique_ptr<uint8_t[]> mem; uint8_t* base = nullptr; size_t size = 0; size_t used = 0; };   // base: the 16-aligned start inside mem
    std::vector<Chunk> chunks;
    size_t cur = 0;   // index of the chunk being filled
    struct Mark { size_t chunk; size_t used; };
    Mark mark() const { return {cur, chunks.empty() ? 0 : chunks[cur].used}; }
    void rewind(Mark m) {
        for (size_t i = m.chunk + 1; i <= cur && i < chunks.size(); ++i) chunks[i].used = 0;
        cur = m.chunk;
        if (!chunks.empty()) chunks[cur].used = m.used;
        // Nothing live any more (the outermost invocation returned): give the extra chunks back, so a deep recursion's
        // memory does not stay with the thread (the first chunk stays: most ticks fit in it).
        if (m.chunk == 0 && m.used == 0 && chunks.size() > 1) chunks.resize(1);
    }
    void* alloc_zero(size_t n) { void* p = alloc(n); std::memset(p, 0, n); return p; }
    void* alloc(size_t n) {   // (not cleared)
        if (n > size_t(INT32_MAX) * 64) throw std::bad_alloc();   // (no frame or table is near this; and n + 15 must not wrap)
        n = (n + 15) & ~size_t(15);
        if (n == 0) n = 16;
        for (;;) {
            if (!chunks.empty()) {
                Chunk& c = chunks[cur];
                if (c.size - c.used >= n) {
                    void* p = c.base + c.used;
                    c.used += n;
#if EMBER_INTERP_POISON
                    std::memset(p, 0xA5, n);   // (tests: whoever reads what was not written sees it)
#endif
                    return p;
                }
                if (cur + 1 < chunks.size()) { ++cur; chunks[cur].used = 0; continue; }
            }
            Chunk c;
            c.size = std::max<size_t>(n, size_t(1) << 20);
            c.mem.reset(new uint8_t[c.size + 16]);
            // 16-align the usable start (the extra 16 bytes of the block are for this)
            const uintptr_t a = reinterpret_cast<uintptr_t>(c.mem.get());
            c.base = c.mem.get() + ((16 - (a & 15)) & 15);
            c.used = 0;
            chunks.push_back(std::move(c));
            cur = chunks.size() - 1;
        }
    }
};
thread_local InterpArena t_interp_arena;
}  // namespace
size_t interp_arena_in_use_for_test() {
    size_t n = 0;
    for (size_t i = 0; i < t_interp_arena.chunks.size() && i <= t_interp_arena.cur; ++i) n += t_interp_arena.chunks[i].used;
    return n;
}
namespace {

struct InterpFrame {
    // The frame buffer: frame_size bytes, addressed as base + frame_off (off
    // is negative). Allocated on the C++ heap (survives recursive calls; the
    // callee's frame is a separate buffer).
    uint8_t* buf_ = nullptr;   // zeroed block from the invocation arena (InterpArena)
    int32_t frame_size = 0;
    InterpFrame() = default;
    uint8_t* data() { return buf_; }
    const uint8_t* data() const { return buf_; }

    // Raw byte pointer to a frame slot: base + off (off negative).
    uint8_t* addr(int32_t off) {
        // off is rbp-negative (<=0); base + off indexes into the buffer.
        return buf_ + intptr_t(frame_size) + intptr_t(off);
    }
    const uint8_t* addr(int32_t off) const {
        return buf_ + intptr_t(frame_size) + intptr_t(off);
    }
    // True when [off, off+len) lies inside the frame buffer.
    bool in_range(int32_t off, int64_t len) const {
        return len >= 0 && int64_t(off) >= -int64_t(frame_size) &&
               int64_t(off) + len <= 0;
    }

    // Read/write a little-endian int of `width` bytes (1/2/4/8) from a slot.
    // These mirror emit_arm64's frame_load64 / load_elem_x9 / store_x9_elem.
    // A slot outside the frame buffer is malformed IR: fail closed (a trap)
    // rather than read/write the neighbouring interpreter heap.
    void check_slot(int32_t off, int32_t width) const {
        if (!in_range(off, width)) {
            EMBER_INTERP_TRAP_THROW(TrapReason::IllegalInstruction,
                "interpret_thin: frame slot outside the frame");
        }
    }
    int64_t load_int(int32_t off, int32_t width, bool signed_) const {
        check_slot(off, width);
        const uint8_t* p = addr(off);
        (void)signed_;   // the caller sign-extends via normalize
        // the byte order is little-endian on every target (a memcpy of the width is the same value as composing the bytes)
        switch (width) {
            case 8: { uint64_t v; std::memcpy(&v, p, 8); return int64_t(v); }
            case 4: { uint32_t v; std::memcpy(&v, p, 4); return int64_t(v); }
            case 2: { uint16_t v; std::memcpy(&v, p, 2); return int64_t(v); }
            case 1: return int64_t(p[0]);
            default: break;
        }
        uint64_t v = 0;
        for (int i = 0; i < width; ++i) v |= uint64_t(p[i]) << (8 * i);
        return int64_t(v);
    }
    void store_int(int32_t off, int32_t width, int64_t val) {
        check_slot(off, width);
        uint8_t* p = addr(off);
        const uint64_t u = uint64_t(val);
        switch (width) {
            case 8: std::memcpy(p, &u, 8); return;
            case 4: { uint32_t v = uint32_t(u); std::memcpy(p, &v, 4); return; }
            case 2: { uint16_t v = uint16_t(u); std::memcpy(p, &v, 2); return; }
            case 1: p[0] = uint8_t(u); return;
            default: break;
        }
        for (int i = 0; i < width; ++i) p[i] = uint8_t(u >> (8 * i));
    }
    // 8-byte load/store (the scalar slot width; mirrors frame_load64/store64).
    int64_t load64(int32_t off) const { return load_int(off, 8, false); }
    void store64(int32_t off, int64_t val) { store_int(off, 8, val); }
    // Float load/store (f32 = 4 bytes, f64 = 8 bytes; little-endian).
    float load_f32(int32_t off) const {
        uint32_t bits = uint32_t(load_int(off, 4, false));
        float f; std::memcpy(&f, &bits, 4); return f;
    }
    double load_f64(int32_t off) const {
        uint64_t bits = uint64_t(load_int(off, 8, false));
        double d; std::memcpy(&d, &bits, 8); return d;
    }
    void store_f32(int32_t off, float f) {
        uint32_t bits; std::memcpy(&bits, &f, 4);
        store_int(off, 4, int64_t(bits));
    }
    void store_f64(int32_t off, double d) {
        uint64_t bits; std::memcpy(&bits, &d, 8);
        store_int(off, 8, int64_t(bits));
    }
};

// VReg storage info (mirrors emit_arm64's EmitCtx::VRegInfo). frame_off != 0
// = the vreg lives in a frame slot; frame_off == 0 = lives in the value
// fallback (emit_arm64's "in x9" case, rare in well-formed lowering).
// The fallback value for a frame_off==0 vreg is stored in InterpCtx::vraw[]
// (uint64_t bits: int64 or double) + InterpCtx::vtag[] (interp_bc::VT_*).
// Only the canonical handlers (exec_fallback_instr, exec_fallback_term) use the
// tags and these records; see thin_interp_bc.hpp for how the decoded
// instructions find a value.
using VRegInfo = interp_bc::BcReg;

// A catch-stack entry (intra-interpreter try/catch = pc-restore, NOT longjmp).
struct CatchEntry {
    uint32_t block_idx = 0;   // the catch-entry block (meta.slot)
    int32_t saved_call_depth = 0;  // call_depth at TryCatch time
};

// Private copies of string literals (ConstStringRef) for ONE outermost
// interpretation (a top-level entry point call, including every script frame
// and native->script re-entry below it on this thread). One buffer per
// (literal instruction, interpreter recursion depth): two live invocations
// never share a buffer (they are at different depths), a loop or a later call
// at the same depth reuses (and re-fills) the same one, so the arena is
// bounded by #literals x max depth — the high-water mark the JIT's per-frame
// StringDecrypt copies already reach on the stack.
//
// The buffers outlive the invocation that filled them: they are freed only
// when the outermost entry point returns. Sema keeps literal-derived slices
// frame-local, but if one escapes anyway (a sema gap) a global still points
// at live, correctly-sized memory for the rest of the run instead of at a
// freed per-invocation buffer (security review of Fu@thin_interp.cpp:801).
// A buffer is allocated once at its exact length and never reallocated.
struct LiteralArena {
    struct Key {
        const ThinInstr* in; uint32_t depth;
        bool operator==(const Key& o) const { return in == o.in && depth == o.depth; }
    };
    struct KeyHash {
        size_t operator()(const Key& k) const {
            return std::hash<const void*>()(k.in) ^ (size_t(k.depth) * 0x9E3779B97F4A7C15ull);
        }
    };
    struct Buf { std::unique_ptr<uint8_t[]> p; size_t n = 0; };
    std::unordered_map<Key, Buf, KeyHash> bufs;  // node-based: a Buf never moves
    uint32_t depth = 0;                          // live interpreter invocations
    uint64_t run = 0;                            // the number of this interpretation (InterpRun::no), unless the host holds an epoch
};
// The arena of the outermost interpretation running on this thread (null
// when none is running). run_top_level installs one if none is active.
thread_local LiteralArena* t_lit_arena = nullptr;
uint64_t next_run() { static std::atomic<uint64_t> last{0}; return last.fetch_add(1, std::memory_order_relaxed) + 1; }
thread_local uint64_t t_held_run = 0;   // InterpHold: the number that the runs of this thread get meanwhile
thread_local Loc t_interp_trap_loc{0, 0};
thread_local int t_interp_trap_nops = 0;
thread_local int64_t t_interp_trap_ops[2] = {0, 0};

// The per-function side tables of the interpreter, kept on the ThinFunction
// itself (so they die with it: a swapped or dropped module frees them).
} // namespace (anonymous)
struct NativePlan;
struct ScriptPlan;
struct SitePlan {   // what the last call from a call site found out (one of the two; replaced, never changed)
    std::atomic<const NativePlan*> native{nullptr};
    std::atomic<const ScriptPlan*> script{nullptr};
    std::atomic<int> made{0};   // a site whose target changes all the time stops making plans
};
struct ThinFunction::InterpSide {
    InterpSide();
    ~InterpSide();
    uint64_t id = 0;                         // no other table ever has this number
    mutable std::atomic<uint64_t> seen_in{0};   // the run (InterpCtx::run) that last compared the fingerprint
    uint32_t nv = 0;                         // VReg table size: max VReg + 2
    size_t n_instrs = 0;                     // fingerprint of the function the tables were made for
    int32_t frame_size = 0;
    bool use_gc_env = false;
    std::shared_ptr<gc::GcFrameMap> gc_map;  // null when the function has no GC roots
    bool entry_has_budget_check = false;     // block 0 holds an explicit BudgetCheck
    int64_t entry_cost = 0;                  // the coarse entry charge: instructions + blocks
    interp_bc::BcFunction bc;                // pre-decoded compact 16-byte bytecode
    std::unique_ptr<SitePlan[]> plans;       // one for each of bc.sites
    mutable std::mutex plans_mu;             // making a plan (not reading one)
    mutable std::vector<std::unique_ptr<const NativePlan>> native_plans;   // (kept until the function goes: another thread may read an old one)
    mutable std::vector<std::unique_ptr<const ScriptPlan>> script_plans;
};
namespace {
constexpr VReg kInterpMaxVReg = VReg(1) << 22;   // the largest register number the interpreter makes tables for
// What says that the tables still belong to the function: the counts, the frame, and for every block its size, its last instruction and its terminator
// (one pass over the blocks, not over the instructions). It is compared once in every run, not at every call: nothing edits a function while it
// runs (a run is one entry from the host, with everything that natives start again below it; see InterpEpoch for hosts that enter often). An edit
// in place that keeps all of these calls invalidate_interp_side().
size_t interp_side_fingerprint(const ThinFunction& f) {
    size_t n = f.blocks.size() + f.frame.gc_ptr_frame_offs.size();
    auto mix = [&](uint64_t v) { n = (n ^ size_t(v)) * size_t(0x100000001b3ull) + 0x9e3779b9u; };
    for (const ThinBlock& b : f.blocks) {
        n += b.instrs.size();
        mix(uint32_t(b.term.kind)); mix(b.term.cond); mix(b.term.ret);
        if (!b.instrs.empty()) { const ThinInstr& l = b.instrs.back(); mix(uint32_t(l.op)); mix(l.dst); mix(l.src1); mix(l.src2); }
    }
    return n;
}
bool g_interp_audit = false;   // interp_set_audit_for_test
std::mutex g_interp_side_mu;   // building the tables (not reading them): two threads running the same function for the first time
const ThinFunction::InterpSide& interp_side_slow(const ThinFunction& f, bool use_gc_env, uint64_t run);
inline const ThinFunction::InterpSide& interp_side_of(const ThinFunction& f, bool use_gc_env, uint64_t run) {
    const ThinFunction::InterpSide* sd = f.interp_side.hot.load(std::memory_order_acquire);
    if (__builtin_expect(sd && sd->seen_in.load(std::memory_order_relaxed) == run && sd->frame_size == f.frame.frame_size && sd->use_gc_env == use_gc_env, 1))
        return *sd;
    return interp_side_slow(f, use_gc_env, run);
}
const ThinFunction::InterpSide& interp_side_slow(const ThinFunction& f, bool use_gc_env, uint64_t run) {
    const size_t n = interp_side_fingerprint(f);
    ThinFunction::InterpSide* sd = f.interp_side.hot.load(std::memory_order_acquire);
    if (sd && sd->n_instrs == n && sd->frame_size == f.frame.frame_size && sd->use_gc_env == use_gc_env) { sd->seen_in.store(run, std::memory_order_relaxed); return *sd; }
    std::lock_guard<std::mutex> lk(g_interp_side_mu);
    sd = f.interp_side.p.get();
    if (sd && sd->n_instrs == n && sd->frame_size == f.frame.frame_size && sd->use_gc_env == use_gc_env) {
        sd->seen_in.store(run, std::memory_order_relaxed);
        f.interp_side.hot.store(sd, std::memory_order_release);
        return *sd;
    }
    if (f.interp_side.p) f.interp_side.retired.push_back(f.interp_side.p);   // (a reader on another thread may still hold the old one)
    auto ns = std::make_shared<ThinFunction::InterpSide>();
    ns->n_instrs = n;
    ns->frame_size = f.frame.frame_size;
    ns->use_gc_env = use_gc_env;
    VReg mx = 0;
    auto see = [&](VReg v) { if (v > mx) mx = v; };
    for (const ThinBlock& b : f.blocks) {
        for (const ThinInstr& in : b.instrs) {
            see(in.dst); see(in.src1); see(in.src2);
            for (VReg a : in.args) see(a);
        }
        see(b.term.cond); see(b.term.ret);
    }
    // A register number far beyond anything the lowering can make (it stops at 131072 instructions for one function) is a
    // malformed function: its dense tables would be gigabytes for every call, and on a 32-bit target their byte count would
    // wrap. Refuse it here, before anything is allocated.
    if (mx > kInterpMaxVReg)
        EMBER_INTERP_TRAP_THROW(TrapReason::IllegalInstruction, "interpret_thin: VReg number beyond the interpreter's limit");
    ns->nv = mx + 2;
    if (!f.blocks.empty())
        for (const ThinInstr& in : f.blocks[0].instrs)
            if (in.op == ThinOp::BudgetCheck) { ns->entry_has_budget_check = true; break; }
    for (const ThinBlock& b : f.blocks) ns->entry_cost += int64_t(b.instrs.size()) + 1;
    if (!f.frame.gc_ptr_frame_offs.empty()) {
        ns->gc_map = std::make_shared<gc::GcFrameMap>();
        ns->gc_map->offs = f.frame.gc_ptr_frame_offs;
    } else if (f.frame.gc_rec_off != 0) {
        ns->gc_map = std::make_shared<gc::GcFrameMap>();
    }
    ns->bc = interp_bc::predecode_function(f, ns->nv, use_gc_env);
#if !defined(__EMSCRIPTEN__)
    if (g_interp_audit) {
        const std::string wrong = interp_bc::audit(ns->bc, f);
        if (!wrong.empty()) {
            std::fprintf(stderr, "interp audit: %s: %s\n", f.name.c_str(), wrong.c_str());
            std::exit(99);
        }
    }
#endif
#if EMBER_INTERP_STATS
    interp_stats::decoded(f, ns->bc);
#endif
    if (!ns->bc.sites.empty()) ns->plans.reset(new SitePlan[ns->bc.sites.size()]);
    ns->seen_in.store(run, std::memory_order_relaxed);
    f.interp_side.p = ns;
    f.interp_side.hot.store(ns.get(), std::memory_order_release);
    return *ns;
}

// The result of one invocation.
struct InterpResult {
    enum class K { None, Int, Float, Slice, Void } kind = K::None;
    int64_t i = 0;
    double f = 0.0;
    int64_t slice_ptr = 0;
    int64_t slice_len = 0;
};

// One entry from the host (run_top_level). What the invocations below it leave behind when a trap ends them is put right there: an invocation
// has no destructor and the way of a call has no `try`, so a call costs no set-up for it. (In the module for browsers without WebAssembly every
// call made where something would have to be cleaned up goes through a JavaScript function of its own.)
struct InterpCtx;
struct InterpRun {
    const uint64_t no;        // what was found out under this number holds until the run ends (InterpHold)
    InterpArena& arena;
    LiteralArena* const lits;
    InterpCtx* top = nullptr;              // the invocation that runs; InterpCtx::caller leads to the ones below it
    std::vector<CatchEntry> catches;       // the open `try` blocks of all invocations, each has its own from InterpCtx::catch_base on
};

// ─── the interpreter context (one per interpret_thin invocation) ───
// It lies in the arena, before the frame and the tables it makes; leave() gives all of that back.
struct InterpCtx {
    const ThinFunction& thf;
    const InterpDispatch& dispatch;
    const CodeGenCtx& ctx;
    context_t* ectx;
    const InterpCrossModuleTables* cross_module_tables;
    const InterpHandleRecords* handle_records;

    InterpFrame frame;
    // Dense per-invocation tables indexed by VReg (blocks from the arena; vinfo and vtag only when the function has an instruction that
    // stays with its canonical handler).
    // vraw[v] holds normalized int64 or double bits when vtag[v] is VT_INT/VT_FLT;
    // vinfo[v] holds {frame_off, type} for VT_HOMED and type-queried VRegs.
    VRegInfo* vinfo = nullptr;
    uint64_t* vraw = nullptr;
    uint8_t* vtag = nullptr;
    uint32_t nv = 0;
    const ThinFunction::InterpSide* side = nullptr;
    const interp_bc::BcFunction* bc = nullptr;
    InterpRun& run;
    InterpCtx* const caller;                       // (null: the host)
    const interp_bc::BcInstr* pc = nullptr;        // behind the instruction that runs: written before anything that can trap or call
    InterpResult result;
    const VRegInfo& vi(VReg v) const { static const VRegInfo z{}; return v < nv ? vinfo[v] : z; }
    VRegInfo& vw(VReg v) {
        if (v >= nv) EMBER_INTERP_TRAP_THROW(TrapReason::IllegalInstruction, "interpret_thin: VReg outside the function's table");
        return vinfo[v];
    }
    void set_homed(VReg v, int32_t off, const Type* ty) {
        vw(v) = {off, ty};
        vtag[v] = (off != 0) ? interp_bc::VT_HOMED : interp_bc::VT_NONE;
    }

    // The catch stack of THIS invocation (its part of InterpRun::catches). A Throw restores to the top entry.
    // A cross-frame throw unwinds through the C++ call stack: run_callee catches it where the calling
    // invocation has a handler; if nobody has, it ends the run (mirroring the JIT's cross-frame
    // longjmp-to-catch).
    const size_t catch_base;
    bool no_catch() const { return run.catches.size() == catch_base; }

    // GC frame record (linked on ctx->gc_frame_head on entry, unlinked on exit).
    gc::GcFrameRecord gc_rec;
    // The per-function GcFrameMap (built from thf.frame.gc_ptr_frame_offs).
    // Cached on the ThinFunction via a mutable side map keyed by &thf so it
    // survives recursive calls (built once per function). For simplicity +
    // thread-safety in the native single-threaded test, we build it fresh per
    // invocation when needed (cheap: a vector of int32_t).
    bool entry_has_budget_check = false;
    int64_t entry_cost = 0;
    gc::GcFrameMap* side_gc_map = nullptr;   // the function's map, kept in its side table
    InterpArena::Mark arena_mark{};

    // The struct-return dest (the hidden return-ptr slot), or null.
    void* struct_ret_dest = nullptr;

    // String-literal copies (ConstStringRef): the outermost interpretation's
    // arena + this invocation's recursion depth in it (see LiteralArena).
    LiteralArena* lits = nullptr;
    uint32_t lit_depth = 0;

    InterpCtx(const ThinFunction& f, const InterpDispatch& d, const CodeGenCtx& c,
              context_t* e, const InterpCrossModuleTables* cm,
              const InterpHandleRecords* hr, void* srd, InterpRun& r, InterpArena::Mark mark,
              const ThinFunction::InterpSide& sd)
        : thf(f), dispatch(d), ctx(c), ectx(e), cross_module_tables(cm),
          handle_records(hr), run(r), caller(r.top), catch_base(r.catches.size()), arena_mark(mark), struct_ret_dest(srd) {
        side = &sd;
        const interp_bc::BcFunction& b = sd.bc;
        bc = &b;
        InterpArena& arena = r.arena;
        const int32_t fs = f.frame.frame_size > 0 ? f.frame.frame_size : 0;
        if (fs > THIN_MAX_FRAME_BYTES)
            EMBER_INTERP_TRAP_THROW(TrapReason::IllegalInstruction, "interpret_thin: the frame is larger than the limit");
        frame.frame_size = f.frame.frame_size;
        nv = sd.nv;
        // One block: the frame, whose top lies at a multiple of 16, then the registers, then the constants (thin_interp_bc.hpp).
        const size_t below = (size_t(fs) + 15) & ~size_t(15), regs = size_t(b.n_regs) * 8, consts = b.consts.size() * 8;
        uint8_t* const fp = static_cast<uint8_t*>(arena.alloc(below + regs + consts)) + below;
        frame.buf_ = fp - fs;
        vraw = reinterpret_cast<uint64_t*>(fp);
        const size_t clear = b.zero_bytes > 0 ? size_t(b.zero_bytes) : 0;
        std::memset(fp - clear, 0, clear + (b.canonical ? regs : 8));
        if (b.zero_to > b.zero_from) std::memset(fp + b.zero_from, 0, size_t(b.zero_to - b.zero_from));
        if (consts) std::memcpy(fp + regs, b.consts.data(), consts);
        if (b.tables) {
            vinfo = static_cast<VRegInfo*>(arena.alloc(sizeof(VRegInfo) * nv));
            vtag = static_cast<uint8_t*>(arena.alloc(nv));
            if (b.canonical) { std::memset(static_cast<void*>(vinfo), 0, sizeof(VRegInfo) * nv); std::memset(vtag, 0, nv); }
            else { std::memcpy(static_cast<void*>(vinfo), b.regs.data(), sizeof(VRegInfo) * nv); std::memcpy(vtag, b.tags.data(), nv); }
        }
        side_gc_map = sd.gc_map.get();
        entry_has_budget_check = sd.entry_has_budget_check;
        entry_cost = sd.entry_cost;
        lits = r.lits;
        lit_depth = lits->depth++;
    }
    // A new invocation in the arena.
    static InterpCtx& enter(const ThinFunction& f, const InterpDispatch& d, const CodeGenCtx& c, context_t* e, const InterpCrossModuleTables* cm,
                            const InterpHandleRecords* hr, void* srd, InterpRun& r, const ThinFunction::InterpSide& sd) {
        const InterpArena::Mark m = r.arena.mark();
        return *new (r.arena.alloc(sizeof(InterpCtx))) InterpCtx(f, d, c, e, cm, hr, srd, r, m, sd);
    }
    // Its end when it returns. (Whoever ends it otherwise, run_callee or run_top_level, puts the same things right.)
    void leave() {
        gc_unlink_frame();
        run.top = caller;
        run.catches.resize(catch_base);
        --lits->depth;
        run.arena.rewind(arena_mark);
    }
    InterpCtx(const InterpCtx&) = delete;
    InterpCtx& operator=(const InterpCtx&) = delete;

    const StructLayoutTable* structs() const { return ctx.structs; }

    // A read of a VReg that no instruction (or param) has defined: VReg 0 is
    // the "no operand" sentinel and reads as 0; anything else is malformed IR
    // (or a lowering bug) and fails closed instead of fabricating a 0 / {0,0}
    // value (K4 / F22 — the JIT emitters refuse such a VReg at compile time).
    static int64_t undefined_read(VReg v) {
        if (v == 0) return 0;
        EMBER_INTERP_TRAP_THROW(TrapReason::IllegalInstruction,
            "interpret_thin: read of an undefined VReg");
    }

    // ─── vreg read/write (mirror emit_arm64's load_int_vreg / pin_int_dst) ───
    // Read a scalar int vreg's value (already normalized when VT_INT).
    int64_t read_int_vreg(VReg v) {
        if (__builtin_expect(v < nv, 1)) {
            const uint8_t t = vtag[v];
            if (__builtin_expect(t == interp_bc::VT_INT, 1))
                return int64_t(vraw[v]);
            if (t == interp_bc::VT_HOMED) {
                const VRegInfo& vr = vinfo[v];
                return normalize_int(frame.load64(vr.frame_off), vr.type);
            }
        }
        return undefined_read(v);
    }
    // Read a float vreg's value (f32 or f64 per its type).
    double read_float_vreg(VReg v) {
        if (__builtin_expect(v < nv, 1)) {
            const uint8_t t = vtag[v];
            if (__builtin_expect(t == interp_bc::VT_FLT, 1)) {
                double d; std::memcpy(&d, &vraw[v], 8); return d;
            }
            if (t == interp_bc::VT_HOMED) {
                const VRegInfo& vr = vinfo[v];
                bool is_f32 = vr.type && vr.type->prim == Prim::F32;
                return is_f32 ? double(frame.load_f32(vr.frame_off))
                              : frame.load_f64(vr.frame_off);
            }
        }
        return double(undefined_read(v));
    }
    // Read a slice/lambda vreg's {ptr, len} (two consecutive frame words).
    void read_slice_vreg(VReg v, int64_t& ptr, int64_t& len) {
        if (__builtin_expect(v < nv, 1)) {
            const uint8_t t = vtag[v];
            if (t == interp_bc::VT_HOMED) {
                const int32_t off = vinfo[v].frame_off;
                ptr = frame.load64(off);
                len = frame.load64(off + 8);
                return;
            }
            if (t == interp_bc::VT_INT) {
                ptr = int64_t(vraw[v]);
                len = (v + 1 < nv) ? int64_t(vraw[v + 1]) : 0;
                return;
            }
        }
        ptr = undefined_read(v); len = 0;
    }

    // Write a scalar int dst vreg (mirrors pin_int_dst).
    void write_int_dst(VReg dst, int32_t off, const Type* ty, int64_t val) {
        if (dst == 0) return;
        int64_t norm = normalize_int(val, ty);
        if (off != 0) {
            frame.store64(off, norm);
            vw(dst) = {off, ty};
            vtag[dst] = interp_bc::VT_HOMED;
        } else {
            vw(dst) = {0, ty};
            vtag[dst] = interp_bc::VT_INT;
            vraw[dst] = uint64_t(norm);
        }
    }
    // Write a float dst vreg (mirrors pin_float_dst).
    void write_float_dst(VReg dst, int32_t off, const Type* ty, double val) {
        if (dst == 0) return;
        const bool is_f32 = ty && ty->prim == Prim::F32;
        if (is_f32) val = double(float(val));
        if (off != 0) {
            if (is_f32) frame.store_f32(off, float(val));
            else        frame.store_f64(off, val);
            vw(dst) = {off, ty};
            vtag[dst] = interp_bc::VT_HOMED;
        } else {
            vw(dst) = {0, ty};
            vtag[dst] = interp_bc::VT_FLT;
            uint64_t bits; std::memcpy(&bits, &val, 8);
            vraw[dst] = bits;
        }
    }
    // Write a slice/lambda dst vreg {ptr, len} (mirrors pin_slice_dst).
    void write_slice_dst(VReg dst, int32_t off, const Type* ty,
                         int64_t ptr, int64_t len) {
        if (dst == 0) return;
        vw(dst).type = ty;
        vw(dst + 1);   // range check before any store
        if (off != 0) {
            frame.store64(off, ptr);
            frame.store64(off + 8, len);
            vw(dst).frame_off = off;
            vtag[dst] = interp_bc::VT_HOMED;
            vw(dst + 1).frame_off = off + 8;
            vw(dst + 1).type = ty;
            vtag[dst + 1] = interp_bc::VT_HOMED;
        } else {
            vw(dst).frame_off = 0;
            vw(dst + 1) = {0, ty};
            vtag[dst] = interp_bc::VT_INT;
            vraw[dst] = uint64_t(ptr);
            vtag[dst + 1] = interp_bc::VT_INT;
            vraw[dst + 1] = uint64_t(len);
        }
    }

    // Is `off` a precise-GC root slot of this frame (gc_ptr_frame_offs)?
    bool gc_root_slot(int32_t off) const {
        for (int32_t o : thf.frame.gc_ptr_frame_offs) if (o == off) return true;
        return false;
    }
    // Resolve a native fn_ptr by name from ctx.natives (mirrors emit_arm64's
    // resolve_native_ptr). Returns nullptr if not found.
    void* resolve_native_ptr(const std::string& name) const {
        if (!ctx.natives) return nullptr;
        auto it = ctx.natives->find(name);
        if (it == ctx.natives->end() || !it->second.fn_ptr) return nullptr;
        return it->second.fn_ptr;
    }

    // GC: link a GcFrameRecord onto ctx->gc_frame_head (mirrors
    // emit_arm64's emit_gc_frame_record_prologue). Called on entry to a fn
    // with gc_ptr_frame_offs non-empty (or gc_rec_off != 0). The record's
    // frame_base = this interpreter frame's buffer base (so the collector
    // computes slot addresses as frame_base + off).
    void gc_link_frame() {
        if (!ectx) return;
        if (thf.frame.gc_ptr_frame_offs.empty() && thf.frame.gc_rec_off == 0) return;
        // Build the per-function GcFrameMap (cheap; cached would need a
        // thread-local side map — fresh per invocation is fine for W0).
        gc_rec.prev = ectx->gc_frame_head;
        // frame_base is the rbp/x29-equivalent (the TOP of the frame buffer):
        // gc_ptr_frame_offs are negative, so the collector's base + off must
        // land inside [buf.data(), buf.data() + frame_size).
        gc_rec.frame_base = frame.addr(0);
        gc_rec.map = side_gc_map;
        ectx->gc_frame_head = &gc_rec;
    }
    void gc_unlink_frame() {
        if (!ectx) return;
        if (thf.frame.gc_ptr_frame_offs.empty() && thf.frame.gc_rec_off == 0) return;
        if (ectx->gc_frame_head == &gc_rec) {
            ectx->gc_frame_head = gc_rec.prev;
        }
    }
};

// ─── native call dispatcher ───
// Inspects the NativeSig's param/ret types + marshals the arg words, then
// calls the fn_ptr via a typed cast matching the C signature. ember natives
// use only int64_t / double / float args (handles + slices are int64_t words)
// + int64_t / double / float / void returns. Struct-by-value native args are
// not used by the standard extensions (string/array/gc); if encountered, the
// arg word is treated as a const void* (best-effort — mirrors the JIT's
// indirect-ptr convention for >16B composites).
//
// `words` is one int64_t per ARG WORD in declaration order (slices = 2 words
// {ptr, len}). The dispatcher consumes words per the sig's param types.
struct NativeCallResult {
    enum class K { None, Int, Float, Unsupported } kind = K::None;   // Unsupported: no typed shape fits (nothing was called)
    int64_t i = 0;
    double f = 0.0;
};

// Arg kind classification (for the typed dispatch).
//   I = int64_t (handles, lengths), D = double, F = float,
//   P = a raw C pointer word (a slice's {ptr} word — e.g. the `uint8_t* p`
//   of string_from_slice(p, len)). A pointer MUST be dispatched through a
//   pointer-typed C signature (int64_t(*)(void*, int64_t)), NOT the all-int
//   int64_t(*)(int64_t, int64_t) path: in WASM a C pointer is 32-bit (i32)
//   while int64_t is i64, so the all-int cast produces a WASM call-signature
//   mismatch ((i64,i64)->i64 vs the callee's (i32,i64)->i64) -> trap. Native
//   (64-bit pointers) is unaffected (void* == int64_t in size). See the
//   pointer-first-arg path in call_native_typed.
enum class NArgK { I, D, F, P };  // int64_t, double, float, raw pointer
struct NativeArgVal {
    NArgK kind = NArgK::I;
    int64_t i = 0;
    double d = 0.0;
    float fl = 0.0f;
};

static NativeArgVal classify_native_arg(const Type* ty, int64_t word) {
    NativeArgVal v;
    if (ty && ty->is_float()) {
        if (ty->prim == Prim::F32) {
            v.kind = NArgK::F;
            uint32_t bits = uint32_t(word);
            std::memcpy(&v.fl, &bits, 4);
        } else {
            v.kind = NArgK::D;
            uint64_t bits = uint64_t(word);
            std::memcpy(&v.d, &bits, 8);
        }
    } else if (ty && ty->is_slice) {
        // The slice's first word is a raw C pointer (e.g. string_from_slice's
        // `uint8_t* p`). Mark it P so the dispatch uses a pointer-typed call.
        v.kind = NArgK::P;
        v.i = word;
    } else {
        v.kind = NArgK::I;
        v.i = word;
    }
    return v;
}

// The shape query (interp_native_shape_typed) walks the same dispatcher with a null function pointer: every call site then
// calls a function of exactly its own type that does nothing, so the query calls no native and never calls through a
// pointer of another type (in WebAssembly such a call is a trap, and the console's own check runs there too).
template <class R, class... A> static R native_probe_fn(A...) { return R(); }
template <class F> struct NativeProbe;
template <class R, class... A> struct NativeProbe<R (*)(A...)> {
    using Fn = R (*)(A...);
    static Fn get() { return &native_probe_fn<R, A...>; }
};
#define NATIVE_FN(F) (fn_ptr ? (F)fn_ptr : NativeProbe<F>::get())

// One thunk per (return, argument kinds): the arguments come from the NativeArgVal words in their own C types.
template <class T> static T native_arg_as(const NativeArgVal& v) {
    if constexpr (std::is_same_v<T, double>) return v.d;
    else if constexpr (std::is_same_v<T, float>) return v.fl;
    else return v.i;
}
template <class R, class... A, size_t... Ix>
static void mixed_call(void* fn, const NativeArgVal* a, NativeCallResult& r, std::index_sequence<Ix...>) {
    using Fn = R (*)(A...);
    if (!fn) {   // the shape query: the shape exists, nothing is called
        r.kind = std::is_void_v<R> ? NativeCallResult::K::None
               : std::is_floating_point_v<R> ? NativeCallResult::K::Float : NativeCallResult::K::Int;
        return;
    }
    if constexpr (std::is_void_v<R>) {
        reinterpret_cast<Fn>(fn)(native_arg_as<A>(a[Ix])...);
        r.kind = NativeCallResult::K::None;
    } else if constexpr (std::is_floating_point_v<R>) {
        r.kind = NativeCallResult::K::Float; r.f = double(reinterpret_cast<Fn>(fn)(native_arg_as<A>(a[Ix])...));
    } else {
        r.kind = NativeCallResult::K::Int; r.i = reinterpret_cast<Fn>(fn)(native_arg_as<A>(a[Ix])...);
    }
}
template <class R, class... Done>
static bool dispatch_mixed_at(void* fn, const NativeArgVal* a, size_t n, NativeCallResult& r) {
    if (sizeof...(Done) == n) { mixed_call<R, Done...>(fn, a, r, std::index_sequence_for<Done...>{}); return true; }
    if constexpr (sizeof...(Done) < 4) {
        switch (a[sizeof...(Done)].kind) {
            case NArgK::I: return dispatch_mixed_at<R, Done..., int64_t>(fn, a, n, r);
            case NArgK::D: return dispatch_mixed_at<R, Done..., double>(fn, a, n, r);
            case NArgK::F: return dispatch_mixed_at<R, Done..., float>(fn, a, n, r);
            default: return false;   // a pointer word: the typed pointer paths above
        }
    }
    return false;
}
template <class R, size_t... Ix>
static void ints_call(void* fn, const NativeArgVal* a, NativeCallResult& r, std::index_sequence<Ix...>) {
    mixed_call<R, decltype((void(Ix), int64_t()))...>(fn, a, r, std::index_sequence<Ix...>{});
}
// 5 to 8 whole-number words with any return (1 to 4 words go through dispatch_mixed).
template <class R> static bool dispatch_ints(void* fn, const NativeArgVal* a, size_t n, NativeCallResult& r) {
    switch (n) {
        case 5: ints_call<R>(fn, a, r, std::make_index_sequence<5>{}); return true;
        case 6: ints_call<R>(fn, a, r, std::make_index_sequence<6>{}); return true;
        case 7: ints_call<R>(fn, a, r, std::make_index_sequence<7>{}); return true;
        case 8: ints_call<R>(fn, a, r, std::make_index_sequence<8>{}); return true;
        default: return false;
    }
}
template <class R> static bool dispatch_mixed(void* fn, const NativeArgVal* a, size_t n, NativeCallResult& r) {
    return dispatch_mixed_at<R>(fn, a, n, r);
}

// The typed dispatch: generate calls for arities 0..4 with the arg kinds that
// actually appear. We use a compact approach: build a small key from the arg
// kinds + dispatch via nested switches. To keep it bounded, we handle the
// common patterns; an unsupported combo throws (none appear in the test
// natives — string/array/gc all use I/I..I, D/D, F/F, or I/F mixes).
static NativeCallResult call_native_typed(void* fn_ptr, const NativeSig& sig,
                                          const NativeArgVal* args, size_t nargs) {
    // ret kind: I (int64_t), D (double), F (float), V (void)
    auto ret_is_int = [&]() { return !sig.ret.is_float() && !sig.ret.is_void(); };
    auto ret_is_double = [&]() { return sig.ret.is_float() && sig.ret.prim != Prim::F32; };
    auto ret_is_float = [&]() { return sig.ret.prim == Prim::F32; };
    auto ret_is_void = [&]() { return sig.ret.is_void(); };

    NativeCallResult r;
    // Helper to extract the C value for arg i in its typed form.
    #define ARG_I(n) args[n].i
    #define ARG_D(n) args[n].d
    #define ARG_F(n) args[n].fl

    // We dispatch by nargs + per-arg kind. To keep the combinatorics bounded,
    // handle arities 0-4 with explicit cases for the combos that appear. For
    // a general fallback, all-int args (the most common) use a variadic-style
    // int64_t call for arities up to 4; float/double/mixed use explicit cases.

    if (nargs == 0) {
        if (ret_is_int())  { using F=int64_t(*)(); r.kind=NativeCallResult::K::Int; r.i=NATIVE_FN(F)(); return r; }
        if (ret_is_double()){using F=double(*)();  r.kind=NativeCallResult::K::Float; r.f=NATIVE_FN(F)(); return r; }
        if (ret_is_float()) {using F=float(*)();   r.kind=NativeCallResult::K::Float; r.f=double(NATIVE_FN(F)()); return r; }
        if (ret_is_void())  { using F=void(*)();   NATIVE_FN(F)(); r.kind=NativeCallResult::K::None; return r; }
    }
    // Pointer-first-arg path: a native whose first param is a raw C pointer
    // (a slice's {ptr} word). The ONLY such native in the standard set is
    // string_from_slice(uint8_t* p, int64_t len) -> int64_t, but this handles
    // the general (ptr, len) + optional trailing int64_t pattern. The pointer
    // MUST be passed through a pointer-typed C signature (void*/uint8_t*),
    // NOT int64_t: in WASM a pointer is i32 while int64_t is i64, so the
    // all-int cast ((i64,i64)->i64) mismatches the callee's real WASM sig
    // ((i32,i64)->i64) and traps. Native (64-bit ptr) is unaffected.
    if (nargs >= 1 && args[0].kind == NArgK::P) {
        void* p0 = reinterpret_cast<void*>(static_cast<uintptr_t>(args[0].i));
        if (nargs == 2 && args[1].kind == NArgK::I) {
            // string_from_slice(uint8_t* p, int64_t len) -> int64_t handle
            if (ret_is_int())  { using F=int64_t(*)(void*, int64_t); r.kind=NativeCallResult::K::Int; r.i=NATIVE_FN(F)(p0, ARG_I(1)); return r; }
            if (ret_is_void())  { using F=void(*)(void*, int64_t);   NATIVE_FN(F)(p0, ARG_I(1)); r.kind=NativeCallResult::K::None; return r; }
        }
        if (nargs == 1) {
            // (void*) -> int64_t  (no standard native uses this; kept for safety)
            if (ret_is_int())  { using F=int64_t(*)(void*); r.kind=NativeCallResult::K::Int; r.i=NATIVE_FN(F)(p0); return r; }
        }
        if (nargs == 4 && args[1].kind == NArgK::I && args[2].kind == NArgK::P && args[3].kind == NArgK::I && ret_is_int()) {
            // two slices (pointer, length, pointer, length) -> int64_t: the maps with text keys and the comparison of two texts. Both
            // pointers go through pointer-typed parameters, for the reason above.
            void* p2 = reinterpret_cast<void*>(static_cast<uintptr_t>(args[2].i));
            using F = int64_t(*)(void*, int64_t, void*, int64_t);
            r.kind = NativeCallResult::K::Int; r.i = NATIVE_FN(F)(p0, ARG_I(1), p2, ARG_I(3)); return r;
        }
        if (nargs == 3 && args[1].kind == NArgK::I && args[2].kind == NArgK::I) {
            // (void*, int64_t, int64_t) -> int64_t
            if (ret_is_int())  { using F=int64_t(*)(void*, int64_t, int64_t); r.kind=NativeCallResult::K::Int; r.i=NATIVE_FN(F)(p0, ARG_I(1), ARG_I(2)); return r; }
            if (ret_is_void())  { using F=void(*)(void*, int64_t, int64_t);   NATIVE_FN(F)(p0, ARG_I(1), ARG_I(2)); r.kind=NativeCallResult::K::None; return r; }
        }
    }
    // For nargs 1-4, dispatch on the arg-kind pattern. All-int (the most
    // common) uses a typed int64_t call; float/double/mixed use explicit cases.

    // All-int path (most natives): int64_t(*)(int64_t, ...). Handle up to 4.
    bool all_int = true;
    for (size_t i = 0; i < nargs; ++i) if (args[i].kind != NArgK::I) { all_int = false; break; }
    if (all_int) {
        if (nargs == 1) {
            if (ret_is_int())  { using F=int64_t(*)(int64_t); r.kind=NativeCallResult::K::Int; r.i=NATIVE_FN(F)(ARG_I(0)); return r; }
            if (ret_is_double()){using F=double(*)(int64_t);  r.kind=NativeCallResult::K::Float; r.f=NATIVE_FN(F)(ARG_I(0)); return r; }
            if (ret_is_float()) {using F=float(*)(int64_t);   r.kind=NativeCallResult::K::Float; r.f=double(NATIVE_FN(F)(ARG_I(0))); return r; }
            if (ret_is_void())  { using F=void(*)(int64_t);   NATIVE_FN(F)(ARG_I(0)); r.kind=NativeCallResult::K::None; return r; }
        } else if (nargs == 2) {
            if (ret_is_int())  { using F=int64_t(*)(int64_t,int64_t); r.kind=NativeCallResult::K::Int; r.i=NATIVE_FN(F)(ARG_I(0),ARG_I(1)); return r; }
            if (ret_is_double()){using F=double(*)(int64_t,int64_t);  r.kind=NativeCallResult::K::Float; r.f=NATIVE_FN(F)(ARG_I(0),ARG_I(1)); return r; }
            if (ret_is_float()) {using F=float(*)(int64_t,int64_t);   r.kind=NativeCallResult::K::Float; r.f=double(NATIVE_FN(F)(ARG_I(0),ARG_I(1))); return r; }
            if (ret_is_void())  { using F=void(*)(int64_t,int64_t);   NATIVE_FN(F)(ARG_I(0),ARG_I(1)); r.kind=NativeCallResult::K::None; return r; }
        } else if (nargs == 3) {
            if (ret_is_int())  { using F=int64_t(*)(int64_t,int64_t,int64_t); r.kind=NativeCallResult::K::Int; r.i=NATIVE_FN(F)(ARG_I(0),ARG_I(1),ARG_I(2)); return r; }
            if (ret_is_void())  { using F=void(*)(int64_t,int64_t,int64_t);   NATIVE_FN(F)(ARG_I(0),ARG_I(1),ARG_I(2)); r.kind=NativeCallResult::K::None; return r; }
            if (ret_is_double()){using F=double(*)(int64_t,int64_t,int64_t); r.kind=NativeCallResult::K::Float; r.f=NATIVE_FN(F)(ARG_I(0),ARG_I(1),ARG_I(2)); return r; }
            if (ret_is_float()) {using F=float(*)(int64_t,int64_t,int64_t);  r.kind=NativeCallResult::K::Float; r.f=double(NATIVE_FN(F)(ARG_I(0),ARG_I(1),ARG_I(2))); return r; }
        } else if (nargs == 4) {
            if (ret_is_int())  { using F=int64_t(*)(int64_t,int64_t,int64_t,int64_t); r.kind=NativeCallResult::K::Int; r.i=NATIVE_FN(F)(ARG_I(0),ARG_I(1),ARG_I(2),ARG_I(3)); return r; }
            if (ret_is_void())  { using F=void(*)(int64_t,int64_t,int64_t,int64_t);   NATIVE_FN(F)(ARG_I(0),ARG_I(1),ARG_I(2),ARG_I(3)); r.kind=NativeCallResult::K::None; return r; }
        } else if (nargs == 5 && ret_is_int()) {
            using F=int64_t(*)(int64_t,int64_t,int64_t,int64_t,int64_t); r.kind=NativeCallResult::K::Int; r.i=NATIVE_FN(F)(ARG_I(0),ARG_I(1),ARG_I(2),ARG_I(3),ARG_I(4)); return r;
        } else if (nargs == 6 && ret_is_int()) {
            using F=int64_t(*)(int64_t,int64_t,int64_t,int64_t,int64_t,int64_t); r.kind=NativeCallResult::K::Int; r.i=NATIVE_FN(F)(ARG_I(0),ARG_I(1),ARG_I(2),ARG_I(3),ARG_I(4),ARG_I(5)); return r;
        } else if (nargs == 7 && ret_is_int()) {
            using F=int64_t(*)(int64_t,int64_t,int64_t,int64_t,int64_t,int64_t,int64_t); r.kind=NativeCallResult::K::Int; r.i=NATIVE_FN(F)(ARG_I(0),ARG_I(1),ARG_I(2),ARG_I(3),ARG_I(4),ARG_I(5),ARG_I(6)); return r;
        } else if (nargs == 8 && ret_is_int()) {   // thing_put (kind, x, y, z and four words)
            using F=int64_t(*)(int64_t,int64_t,int64_t,int64_t,int64_t,int64_t,int64_t,int64_t); r.kind=NativeCallResult::K::Int; r.i=NATIVE_FN(F)(ARG_I(0),ARG_I(1),ARG_I(2),ARG_I(3),ARG_I(4),ARG_I(5),ARG_I(6),ARG_I(7)); return r;
        }
    }
    // All-double path (f64 natives like add_d).
    bool all_double = true;
    for (size_t i = 0; i < nargs; ++i) if (args[i].kind != NArgK::D) { all_double = false; break; }
    if (all_double) {
        if (nargs == 1) {
            if (ret_is_double()){using F=double(*)(double); r.kind=NativeCallResult::K::Float; r.f=NATIVE_FN(F)(ARG_D(0)); return r; }
            if (ret_is_int())  { using F=int64_t(*)(double); r.kind=NativeCallResult::K::Int; r.i=NATIVE_FN(F)(ARG_D(0)); return r; }
        } else if (nargs == 2) {
            if (ret_is_double()){using F=double(*)(double,double); r.kind=NativeCallResult::K::Float; r.f=NATIVE_FN(F)(ARG_D(0),ARG_D(1)); return r; }
            if (ret_is_int())  { using F=int64_t(*)(double,double); r.kind=NativeCallResult::K::Int; r.i=NATIVE_FN(F)(ARG_D(0),ARG_D(1)); return r; }
        } else if (nargs == 3) {
            if (ret_is_double()){using F=double(*)(double,double,double); r.kind=NativeCallResult::K::Float; r.f=NATIVE_FN(F)(ARG_D(0),ARG_D(1),ARG_D(2)); return r; }
        }
    }
    // All-float path (f32 natives like add_f, f32add).
    bool all_float = true;
    for (size_t i = 0; i < nargs; ++i) if (args[i].kind != NArgK::F) { all_float = false; break; }
    if (all_float) {
        if (nargs == 1) {
            if (ret_is_float()) {using F=float(*)(float); r.kind=NativeCallResult::K::Float; r.f=double(NATIVE_FN(F)(ARG_F(0))); return r; }
        } else if (nargs == 2) {
            if (ret_is_float()) {using F=float(*)(float,float); r.kind=NativeCallResult::K::Float; r.f=double(NATIVE_FN(F)(ARG_F(0),ARG_F(1))); return r; }
            if (ret_is_void())  { using F=void(*)(float,float); NATIVE_FN(F)(ARG_F(0),ARG_F(1)); r.kind=NativeCallResult::K::None; return r; }
        } else if (nargs == 3) {
            if (ret_is_float()) {using F=float(*)(float,float,float); r.kind=NativeCallResult::K::Float; r.f=double(NATIVE_FN(F)(ARG_F(0),ARG_F(1),ARG_F(2))); return r; }
            if (ret_is_int())   {using F=int64_t(*)(float,float,float); r.kind=NativeCallResult::K::Int; r.i=NATIVE_FN(F)(ARG_F(0),ARG_F(1),ARG_F(2)); return r; }   // __vox_seefar
        }
    }
    // Mixed paths (array_set_f32: I,I,F->void; array_get_f32: I,I->F;
    // array_push_f32: I,F->void; string_from_f32: F->handle; etc.)
    if (nargs == 2) {
        // I, F -> F  (array_get_f32)
        if (args[0].kind == NArgK::I && args[1].kind == NArgK::F && ret_is_float()) {
            using F = float(*)(int64_t, float);
            r.kind = NativeCallResult::K::Float; r.f = double(NATIVE_FN(F)(ARG_I(0), ARG_F(1))); return r;
        }
        // I, F -> void (array_push_f32)
        if (args[0].kind == NArgK::I && args[1].kind == NArgK::F && ret_is_void()) {
            using F = void(*)(int64_t, float);
            NATIVE_FN(F)(ARG_I(0), ARG_F(1)); r.kind = NativeCallResult::K::None; return r;
        }
    }
    if (nargs == 3) {
        // I, I, F -> void (array_set_f32)
        if (args[0].kind == NArgK::I && args[1].kind == NArgK::I && args[2].kind == NArgK::F && ret_is_void()) {
            using F = void(*)(int64_t, int64_t, float);
            NATIVE_FN(F)(ARG_I(0), ARG_I(1), ARG_F(2)); r.kind = NativeCallResult::K::None; return r;
        }
        // I, I, F -> F
        if (args[0].kind == NArgK::I && args[1].kind == NArgK::I && args[2].kind == NArgK::F && ret_is_float()) {
            using F = float(*)(int64_t, int64_t, float);
            r.kind = NativeCallResult::K::Float; r.f = double(NATIVE_FN(F)(ARG_I(0), ARG_I(1), ARG_F(2))); return r;
        }
        // I, I, I -> F (array_get_f32 is 2 args; keep for safety)
    }
    if (nargs == 1) {
        // F -> I / handle(I) (e.g. string_from_f32: f32 -> string handle)
        if (args[0].kind == NArgK::F && ret_is_int()) {
            using F = int64_t(*)(float);
            r.kind = NativeCallResult::K::Int; r.i = NATIVE_FN(F)(ARG_F(0)); return r;
        }
        // D -> I (f64->i64 native, rare)
        if (args[0].kind == NArgK::D && ret_is_int()) {
            using F = int64_t(*)(double);
            r.kind = NativeCallResult::K::Int; r.i = NATIVE_FN(F)(ARG_D(0)); return r;
        }
    }
    // Audio / raw-buffer shapes (conformance W0): audio_store_sample (I,I,I,F)->V, audio_store_sample_f64 (I,I,I,D)->V,
    // store_f64 (I,I,D)->V, audio_add_event (6 x I)->V.
    if (nargs == 4 && ret_is_void() && args[0].kind == NArgK::I && args[1].kind == NArgK::I && args[2].kind == NArgK::I) {
        if (args[3].kind == NArgK::F) {
            using F = void(*)(int64_t, int64_t, int64_t, float);
            NATIVE_FN(F)(ARG_I(0), ARG_I(1), ARG_I(2), ARG_F(3)); r.kind = NativeCallResult::K::None; return r;
        }
        if (args[3].kind == NArgK::D) {
            using F = void(*)(int64_t, int64_t, int64_t, double);
            NATIVE_FN(F)(ARG_I(0), ARG_I(1), ARG_I(2), ARG_D(3)); r.kind = NativeCallResult::K::None; return r;
        }
    }
    if (nargs == 3 && ret_is_void() && args[0].kind == NArgK::I && args[1].kind == NArgK::I && args[2].kind == NArgK::D) {
        using F = void(*)(int64_t, int64_t, double);
        NATIVE_FN(F)(ARG_I(0), ARG_I(1), ARG_D(2)); r.kind = NativeCallResult::K::None; return r;
    }
    if (nargs == 6 && all_int && ret_is_void()) {
        using F = void(*)(int64_t, int64_t, int64_t, int64_t, int64_t, int64_t);
        NATIVE_FN(F)(ARG_I(0), ARG_I(1), ARG_I(2), ARG_I(3), ARG_I(4), ARG_I(5)); r.kind = NativeCallResult::K::None; return r;
    }
    // Every other mix of whole numbers (I), doubles (D) and floats (F) up to four arguments, with any return: one thunk per
    // shape, picked by the argument kinds. (In WebAssembly a call through a pointer must match the callee's types exactly,
    // so a shape is either in this list or not callable; natively native_call_generic takes what is left.)
    if (nargs >= 1 && nargs <= 4) {
        NativeCallResult mr;
        bool done = false;
        if (ret_is_int())         done = dispatch_mixed<int64_t>(fn_ptr, args, nargs, mr);
        else if (ret_is_double()) done = dispatch_mixed<double>(fn_ptr, args, nargs, mr);
        else if (ret_is_float())  done = dispatch_mixed<float>(fn_ptr, args, nargs, mr);
        else if (ret_is_void())   done = dispatch_mixed<void>(fn_ptr, args, nargs, mr);
        if (done) return mr;
    }
    if (nargs >= 5 && nargs <= 8 && all_int) {
        NativeCallResult mr;
        bool done = false;
        if (ret_is_int())         done = dispatch_ints<int64_t>(fn_ptr, args, nargs, mr);
        else if (ret_is_double()) done = dispatch_ints<double>(fn_ptr, args, nargs, mr);
        else if (ret_is_float())  done = dispatch_ints<float>(fn_ptr, args, nargs, mr);
        else if (ret_is_void())   done = dispatch_ints<void>(fn_ptr, args, nargs, mr);
        if (done) return mr;
    }
    #undef ARG_I
    #undef ARG_D
    #undef ARG_F
    r.kind = NativeCallResult::K::Unsupported;
    return r;
}

// A native call: the typed list first (the only way in WebAssembly); a shape it lacks goes to the general call by the
// machine's own rules where one exists (native_call_generic.hpp), else it traps as it always did.
static NativeCallResult call_native(void* fn_ptr, const NativeSig& sig, const NativeArgVal* args, size_t nargs) {
    NativeCallResult r = call_native_typed(fn_ptr, sig, args, nargs);
    if (r.kind != NativeCallResult::K::Unsupported) return r;
    // the general call returns one machine word or one float: a slice, a lambda, an array or a by-value struct
    // (prim Void + struct_name; opaque handles like string/array/map have prim I64) is not one
    const bool ret_is_aggregate = sig.ret.is_slice || sig.ret.is_lambda || sig.ret.array_len != 0 ||
                                  (sig.ret.prim == Prim::Void && !sig.ret.struct_name.empty());
    if (native_call_generic_available() && nargs <= kGenericNativeMaxArgs && !ret_is_aggregate) {
        GenArg ga[kGenericNativeMaxArgs];
        for (size_t i = 0; i < nargs; ++i) {
            switch (args[i].kind) {
                case NArgK::F: { uint32_t b; std::memcpy(&b, &args[i].fl, 4); ga[i] = GenArg{GenArgK::F32, b}; break; }
                case NArgK::D: { uint64_t b; std::memcpy(&b, &args[i].d, 8); ga[i] = GenArg{GenArgK::F64, b}; break; }
                default: ga[i] = GenArg{GenArgK::Int, uint64_t(args[i].i)}; break;
            }
        }
        const GenRetK rk = sig.ret.is_void() ? GenRetK::Void
                         : sig.ret.is_float() ? (sig.ret.prim == Prim::F32 ? GenRetK::F32 : GenRetK::F64)
                         : GenRetK::Int;
        GenRet gr;
        if (native_call_generic(fn_ptr, ga, nargs, rk, gr)) {
            NativeCallResult out;
            if (rk == GenRetK::Int) { out.kind = NativeCallResult::K::Int; out.i = int64_t(gr.i); }
            else if (rk != GenRetK::Void) { out.kind = NativeCallResult::K::Float; out.f = gr.f; }
            return out;
        }
    }
    EMBER_INTERP_TRAP_THROW(TrapReason::IllegalInstruction,
        "interpret_thin: unsupported native signature '" + sig.name + "'");
}

// ─── forward decl ───
static void interpret_thin_impl(InterpCtx& ic);   // runs it to its end; the result is in ic.result

// ─── K1: call-site vs callee word-layout check ───
// The interpreter passes a script call's arguments as a flat word array and
// place_params reinterprets each word per the CALLEE's declared param type.
// If the call site's layout differs (a handle whose real target has another
// signature), two integers become a slice {ptr,len} (arbitrary read/write
// that also defeats BoundsCheck), a slice leaks its pointer as an integer,
// an integer becomes a struct pointer that is memcpy'd from, or a struct-
// returning callee writes through a missing return buffer. Every script call
// therefore compares the caller's word kinds (from the call instruction)
// with the callee's (from callee->frame.params) and traps BadCallTarget on
// any mismatch, before a single word is placed.
enum class WordKind : uint8_t { Int, F32, F64, SlicePtr, SliceLen, LamSlot, LamEnv, Agg };
struct CallWord {
    WordKind k = WordKind::Int;
    const Type* t = nullptr;  // SlicePtr / Agg: the full type (element / layout identity)
};

// A fixed-capacity vector whose storage comes from the invocation arena (zeroed; whoever makes one takes the arena's mark before and goes back to
// it after): a call's argument words and layout classes cost neither a heap allocation nor C++ stack, which keeps the native stack one
// interpreted call needs as small as it was. Only what the interpreter uses: push_back, size, [], data.
template <class T> class ArenaVec {
public:
    void init(InterpArena& a, size_t cap) { cap_ = cap; p_ = static_cast<T*>(a.alloc_zero(sizeof(T) * cap)); }
    void push_back(const T& v) {
        if (n_ >= cap_) EMBER_INTERP_TRAP_THROW(TrapReason::IllegalInstruction, "interpret_thin: call with more words than operands");
        p_[n_++] = v;
    }
    size_t size() const { return n_; }
    const T& operator[](size_t i) const { return p_[i]; }
    T* data() { return p_; }
    const T* data() const { return p_; }
private:
    T* p_ = nullptr;
    size_t n_ = 0, cap_ = 0;
};

// Classify one declared param (callee side). Mirrors place_params' order.
template <class Out>
static void push_param_words(const Type* pt, const StructLayoutTable* structs, Out& out) {
    if (is_registered_struct(pt, structs) || (pt && pt->array_len > 0)) {
        out.push_back({WordKind::Agg, pt});
    } else if (pt && pt->is_slice) {
        out.push_back({WordKind::SlicePtr, pt});
        out.push_back({WordKind::SliceLen, pt});
    } else if (pt && pt->is_lambda) {
        out.push_back({WordKind::LamSlot, pt});
        out.push_back({WordKind::LamEnv, pt});
    } else if (pt && pt->is_float()) {
        out.push_back({pt->prim == Prim::F32 ? WordKind::F32 : WordKind::F64, pt});
    } else {
        out.push_back({WordKind::Int, pt});
    }
}

static bool same_type(const Type* a, const Type* b) {
    return a && b && a->same(*b);
}

static bool call_words_match(const CallWord& a, const CallWord& b,
                             const StructLayoutTable* structs) {
    if (a.k != b.k) return false;
    switch (a.k) {
    case WordKind::SlicePtr:
        // The element type decides how far an index reaches and whether the
        // elements are themselves pointers: u8[] vs i64[] (or a slice of
        // structs holding slices) must not be interchangeable.
        return same_type(a.t, b.t);
    case WordKind::Agg:
        return same_type(a.t, b.t) && value_bytes(a.t, structs) == value_bytes(b.t, structs);
    default:
        return true;  // scalar word classes carry no pointer provenance
    }
}

// Does `thf` look like a synthetic lambda body (hidden __env first param)?
static bool is_lambda_body(const ThinFunction& thf) {
    for (const auto& p : thf.frame.params) {
        if (p.ty == nullptr) continue;  // __struct_ret_ptr sentinel
        return p.name == "__env";
    }
    return false;
}

// The return-shape classes that must agree. Plain scalars (int / bool /
// float / void) are interchangeable here: the interpreter writes the result
// through the caller's declared type, so a scalar mismatch cannot forge a
// pointer. Pairs and aggregates must match exactly.
static bool call_rets_match(const Type* caller_ret, bool caller_ret_struct,
                            const ThinFunction& callee, const StructLayoutTable* structs) {
    if (caller_ret_struct != callee.frame.returns_struct_by_ptr) return false;
    const Type* cr = callee.ret_type;
    if (caller_ret_struct)
        return same_type(caller_ret, cr) && value_bytes(caller_ret, structs) == value_bytes(cr, structs);
    const bool a_slice = caller_ret && caller_ret->is_slice;
    const bool b_slice = cr && cr->is_slice;
    const bool a_lam = caller_ret && caller_ret->is_lambda;
    const bool b_lam = cr && cr->is_lambda;
    if (a_slice != b_slice || a_lam != b_lam) return false;
    if (a_slice) return same_type(caller_ret, cr);
    // a by-value aggregate the caller does not treat as struct-return
    // (fixed arrays are not a supported return form) must not slip through
    const bool b_agg = is_registered_struct(cr, structs) || (cr && cr->array_len > 0);
    return !b_agg;
}

// Place the incoming args into the callee's frame per thf.frame.params.
// `args` is one int64_t word per param slot (slices = 2 words, structs =
// 1 word = const void* to the bytes, floats = bit-cast). Mirrors emit_arm64's
// emit_param_spills (the AAPCS64 register->frame spill), but the interpreter
// reads from the flat word array instead of registers.
//
// Parameters are NOT addressable as VRegs (RC40(3) / F21, as on ARM64): IR
// reads a parameter with a LoadFrame of its slot, which is all the lowering
// ever emits. The legacy "parameter words are VRegs 1..N" seeding is gone:
// the lowering reuses those numbers for its own temporaries, so a use of an
// undefined VReg that collided with a parameter number (a pass / lowering
// bug, or malformed loaded IR) read the script-chosen argument — and a pair
// read of a scalar parameter's number forged a {ptr, len} from two scalar
// arguments — instead of failing closed. Such a use now reaches
// undefined_read (IllegalInstruction).
static void place_params(InterpCtx& ic, const int64_t* args, size_t nargs) {
    const ThinFunction& thf = ic.thf;
    size_t word = 0;         // next arg word to consume

    // Struct-by-ptr return: the hidden dest ptr is the FIRST param entry
    // (p.ty == nullptr sentinel). Spill it to struct_ret_ptr_offset. The dest
    // ptr is ic.struct_ret_dest (the caller-provided buffer). A struct-
    // returning function called without a buffer would write the result
    // through address 0 (WASM linear memory [0, sizeof(S)) / a native null
    // deref): fail closed instead.
    if (thf.frame.returns_struct_by_ptr && !ic.struct_ret_dest) {
        EMBER_INTERP_TRAP_THROW(TrapReason::BadCallTarget,
            "interpret_thin: struct-returning function called without a return buffer");
    }
    if (thf.frame.returns_struct_by_ptr && thf.frame.struct_ret_ptr_offset != 0) {
        int64_t dest_ptr = intptr_t(ic.struct_ret_dest);
        ic.frame.store64(thf.frame.struct_ret_ptr_offset, dest_ptr);
        // the sentinel param entry (p.ty == nullptr) is skipped in the loop
    }

    // Every word the callee's params consume must be supplied (and no more):
    // script calls are layout-checked before they get here (K1), so a count
    // mismatch is a host misuse — trap rather than zero-fill / misplace.
    auto arg_count_trap = []() {
        EMBER_INTERP_TRAP_THROW(TrapReason::BadCallTarget,
            "interpret_thin: argument word count does not match the callee's parameters");
    };
    for (const auto& p : thf.frame.params) {
        const Type* pt = p.ty;
        if (pt == nullptr) continue;  // skip the __struct_ret_ptr sentinel
        if (word >= nargs) arg_count_trap();

        if (is_registered_struct(pt, ic.structs()) || pt->array_len > 0) {
            // struct / fixed-array by value: the arg word is a const void* to
            // the struct bytes. memcpy value_bytes(pt) into the frame slot.
            // (Mirrors emit_arm64's spill_struct_param indirect path — the
            // callee copies the bytes into its frame slot.)
            const void* src = reinterpret_cast<const void*>(intptr_t(args[word]));
            if (!src) {
                EMBER_INTERP_TRAP_THROW(TrapReason::BadCallTarget,
                    "interpret_thin: null by-value struct argument");
            }
            int32_t sz = value_bytes(pt, ic.structs());
            ic.frame.check_slot(p.off, sz);  // malformed IR: never past the frame
            std::memcpy(ic.frame.addr(p.off), src, size_t(sz));
            ++word;
            continue;
        }
        if (pt->is_slice || pt->is_lambda) {
            // slice/lambda: 2 words {ptr, len}. ptr at p.off, len at p.off+8.
            if (word + 1 >= nargs) arg_count_trap();
            ic.frame.store64(p.off, args[word]);
            ic.frame.store64(p.off + 8, args[word + 1]);
            word += 2;
            continue;
        }
        if (pt->is_float()) {
            // float: the word is the bit-cast double/f32. Store to the slot.
            if (pt->prim == Prim::F32) {
                float fv; uint32_t bits = uint32_t(args[word]);
                std::memcpy(&fv, &bits, 4);
                ic.frame.store_f32(p.off, fv);
            } else {
                double dv; uint64_t bits = uint64_t(args[word]);
                std::memcpy(&dv, &bits, 8);
                ic.frame.store_f64(p.off, dv);
            }
            ++word;
            continue;
        }
        // scalar int/bool: 1 word. Store 8 bytes (normalize at use).
        ic.frame.store64(p.off, args[word]);
        ++word;
    }
    if (word != nargs) arg_count_trap();
}

// Marshal a call's args from the caller's vregs/frame into a flat word array
// for the callee. Mirrors emit_arm64's marshal_call_args (the AAPCS64 reg
// marshaling), but the interpreter builds a word array instead of filling
// registers. Returns the word array + the number of words.
//
// `ret_struct` — true when the call returns a struct by ptr (args[0] is the
// hidden dest encoding). The dest ptr is extracted + written to
// *out_struct_ret_dest.
struct MarshaledCall {
    ArenaVec<int64_t> words;
    ArenaVec<CallWord> kinds;      // parallel to words: the call site's layout (K1)
    void* struct_ret_dest = nullptr;  // the hidden dest for a struct-return callee
};

static void marshal_call_args(InterpCtx& ic, const ThinInstr& in,
                              bool ret_struct, MarshaledCall& mc) {
    size_t arg_start = 0;
    if (ret_struct) {
        // Decode the hidden dest (args[0]). Mirrors emit_arm64's marshal.
        VReg a0 = in.args.empty() ? 0 : in.args[0];
        int32_t afo0 = in.arg_frame_offs.empty() ? -1 : in.arg_frame_offs[0];
        if (a0 != 0 && afo0 == -1) {
            // dest ptr is in this vreg (a loaded/computed ptr)
            mc.struct_ret_dest = reinterpret_cast<void*>(intptr_t(ic.read_int_vreg(a0)));
        } else {
            // dest is a frame slot: dest = &frame[afo0]. The callee writes
            // value_bytes(ret) there: malformed IR must not aim it outside
            // the caller's frame buffer.
            ic.frame.check_slot(afo0, value_bytes(in.ret_type, ic.structs()));
            mc.struct_ret_dest = ic.frame.addr(afo0);
        }
        arg_start = 1;
    }
    for (size_t i = arg_start; i < in.args.size(); ++i) {
        VReg v = in.args[i];
        const Type* ty = i < in.arg_types.size() ? in.arg_types[i] : nullptr;
        int32_t afo = i < in.arg_frame_offs.size() ? in.arg_frame_offs[i] : -1;
        // struct-by-value arg: vreg sentinel (v==0) + arg_frame_offs[i] = slot
        if (v == 0 && afo != -1) {
            // The struct lives in the caller's frame at afo. Pass a POINTER to
            // it (the callee memcpys from it). Mirrors emit_arm64's
            // marshal_struct_arg indirect path. The callee copies
            // value_bytes(param) (== value_bytes(ty) once the K1 layout check
            // passes) from it: keep that read inside the caller's frame.
            ic.frame.check_slot(afo, value_bytes(ty, ic.structs()));
            mc.words.push_back(int64_t(intptr_t(ic.frame.addr(afo))));
            mc.kinds.push_back({WordKind::Agg, ty});
            continue;
        }
        if (ty && (ty->is_slice || ty->is_lambda)) {
            // slice: 2 words {ptr, len}. The len VReg is the NEXT args[] entry.
            int64_t ptr, len;
            ic.read_slice_vreg(v, ptr, len);
            mc.words.push_back(ptr);
            mc.words.push_back(len);
            if (ty->is_slice) {
                mc.kinds.push_back({WordKind::SlicePtr, ty});
                mc.kinds.push_back({WordKind::SliceLen, ty});
            } else {
                mc.kinds.push_back({WordKind::LamSlot, ty});
                mc.kinds.push_back({WordKind::LamEnv, ty});
            }
            ++i;  // consume the len VReg
            continue;
        }
        if (ty && ty->is_float()) {
            // float: bit-cast the double/f32 into a word.
            double d = ic.read_float_vreg(v);
            if (ty->prim == Prim::F32) {
                float fv = float(d); uint32_t bits;
                std::memcpy(&bits, &fv, 4);
                mc.words.push_back(int64_t(uint64_t(bits)));
                mc.kinds.push_back({WordKind::F32, ty});
            } else {
                uint64_t bits; std::memcpy(&bits, &d, 8);
                mc.words.push_back(int64_t(bits));
                mc.kinds.push_back({WordKind::F64, ty});
            }
            continue;
        }
        // scalar int/bool: 1 word (normalized).
        mc.words.push_back(ic.read_int_vreg(v));
        mc.kinds.push_back({WordKind::Int, ty});
    }
}

// ─── string literals ───
// slice {ptr, len} over a private copy of the literal's bytes
// (rodata[addend..addend+len), XOR-decrypted with imm.i for
// StringDecrypt). The slice is writable at the language level
// (`s[i] = v`), so it must NOT alias thf.rodata: that vector is
// shared by every later call, recursion level and context
// running this module, and a write would persist into all of
// them. One private buffer per literal instruction per
// recursion depth, re-filled on every execution (a loop
// re-reads the original bytes; the buffer address is stable),
// like the JIT's per-frame StringDecrypt copy.
//
// The copy lives in the outermost interpretation's
// LiteralArena, NOT in this invocation's frame (StringDecrypt's
// data_temp_off region is validated but left unused): a
// literal slice that escapes the frame through a sema gap then
// points at live memory holding only literal bytes, instead of
// at a freed frame buffer whose reuse holds slice headers and
// other pointers.
static uint8_t* make_literal(InterpCtx& ic, const ThinInstr& in, int64_t& len) {
    const ThinFunction& thf = ic.thf;
    const bool decrypt = (in.op == ThinOp::StringDecrypt);
    len = int64_t(in.meta.len);
    const size_t addend = size_t(in.meta.addend);
    if (len < 0 || addend > thf.rodata.size() ||
        uint64_t(len) > uint64_t(thf.rodata.size() - addend)) {
        EMBER_INTERP_TRAP_THROW(TrapReason::IllegalInstruction,
            "interpret_thin: string literal outside rodata");
    }
    if (decrypt) {
        const int32_t data_off = in.meta.data_temp_off != 0
            ? in.meta.data_temp_off : in.meta.frame_off;
        if (!ic.frame.in_range(data_off, len)) {
            EMBER_INTERP_TRAP_THROW(TrapReason::IllegalInstruction,
                "interpret_thin: string literal buffer outside the frame");
        }
    }
    if (!ic.lits) {
        EMBER_INTERP_TRAP_THROW(TrapReason::IllegalInstruction,
            "interpret_thin: no literal arena (not under an entry point)");
    }
    LiteralArena::Buf& buf = ic.lits->bufs[LiteralArena::Key{&in, ic.lit_depth}];
    if (!buf.p) {
        // exact length, allocated once (a 1-byte block for "" so
        // the slice pointer is never null)
        buf.p.reset(new uint8_t[len > 0 ? size_t(len) : 1]);
        buf.n = size_t(len);
    } else if (buf.n != size_t(len)) {
        EMBER_INTERP_TRAP_THROW(TrapReason::IllegalInstruction,
            "interpret_thin: string literal length changed");
    }
    const uint8_t* src = thf.rodata.data() + addend;
    uint8_t* dst = buf.p.get();
    if (decrypt) {
        const uint8_t key = uint8_t(in.imm.i);
        for (int64_t i = 0; i < len; ++i) dst[i] = uint8_t(src[i] ^ key);
    } else if (len > 0) {
        std::memcpy(dst, src, size_t(len));
    }
    return dst;
}

// ─── calls ───
// What both ways to call share: the canonical handler, which gathers the words of the arguments from the registers it knows by their tags, and the
// decoded call sites (CALLN, CALLS), which know where each word lies.

// What follows every native, in this order.
static inline void after_native(InterpCtx& ic, const std::string& name) {
    // depth-leave AFTER the native (as the JIT emitters do): a script called back from the native runs one level deeper
    if (ic.ectx && ic.ctx.emit_depth_checks && ic.ectx->call_depth > 0)
        ic.ectx->call_depth--;
    // GA-SAFE-03: an extension store refused an allocation (quota
    // or bad_alloc) and raised a pending trap: deliver it now,
    // regardless of emit_budget_checks (JIT code compiled with
    // CodeGenCtx::native_budget_recheck delivers it right after the
    // native; other JIT code at its next budget check).
    if (ic.ectx && __builtin_expect(ic.ectx->pending_trap != TrapReason::None, 0)) {
        EMBER_INTERP_TRAP_THROW(ic.ectx->pending_trap,
                                ic.ectx->pending_detail);
    }
    // RC58 (round 3): a native that charges work to the
    // budget (ext_gc collection metering) saturates it at 0.
    // Script code never leaves it <= 0 (every budget check
    // traps on remaining <= cost before subtracting), so <= 0
    // here means the native's work exhausted it: trap now
    // instead of letting straight-line code after the native
    // run on until the next entry / back-edge check. The JIT
    // backends trap at that next check; ext_gc additionally
    // refuses further collections once the budget is gone.
    if (ic.ectx && ic.ctx.emit_budget_checks &&
        __builtin_expect(ic.ectx->budget_remaining <= 0, 0)) {
        EMBER_INTERP_TRAP_THROW(TrapReason::BudgetExceeded,
            "budget exceeded (work charged by native '" + name + "')");
    }
}

// A native by its name and the words of its arguments.
static NativeCallResult run_native(InterpCtx& ic, const ThinInstr& in, const int64_t* words, size_t n_words) {
    // Resolve by native_name from ctx.natives.
    const std::string& name = in.meta.native_name;
    const NativeSig* sigp = nullptr;
    if (ic.ctx.natives) {
        auto it = ic.ctx.natives->find(name);
        if (it != ic.ctx.natives->end() && it->second.fn_ptr)
            sigp = &it->second;
    }
    if (!sigp) {
        EMBER_INTERP_TRAP_THROW(TrapReason::IllegalInstruction,
            "interpret_thin: native '" + name + "' not bound");
    }
    const NativeSig& sig = *sigp;
    // Build the typed arg vals from the word array.
    const InterpArena::Mark mark = ic.run.arena.mark();
    ArenaVec<NativeArgVal> avals;
    avals.init(ic.run.arena, sig.params.size() * 2 + 1);
    size_t wi = 0;
    for (const Type& pte : sig.params) {
        const Type* pt = &pte;
        // The call site must have marshalled every word the
        // binding consumes (malformed / loaded IR with too few
        // args must not read past the word array).
        const size_t need = (pt->is_slice || pt->is_lambda) ? 2 : 1;
        if (wi + need > n_words) {
            EMBER_INTERP_TRAP_THROW(TrapReason::IllegalInstruction,
                "interpret_thin: native '" + name + "' called with too few argument words");
        }
        if (pt->is_slice || pt->is_lambda) {
            // slice = 2 words (ptr, len) -> one int64_t arg
            // (the native sees (int64_t ptr, int64_t len)).
            avals.push_back(classify_native_arg(pt, words[wi]));
            avals.push_back(classify_native_arg(&type_i64(), words[wi + 1]));
            wi += 2;
        } else {
            avals.push_back(classify_native_arg(pt, words[wi]));
            ++wi;
        }
    }
    const NativeCallResult ncr = call_native(sig.fn_ptr, sig, avals.data(), avals.size());
    ic.run.arena.rewind(mark);
    after_native(ic, name);
    return ncr;
}

// The function a CallScript / CallIndirect / CallCrossModule goes to, and its module's dispatch table. Traps when there is none.
static const ThinFunction* resolve_callee(InterpCtx& ic, const ThinInstr& in, int64_t handle, const InterpDispatch*& callee_dispatch) {
    callee_dispatch = &ic.dispatch;
    if (in.op == ThinOp::CallScript) {
        int32_t slot = in.meta.slot;
        if (slot < 0 || size_t(slot) >= ic.dispatch.size() || !ic.dispatch[slot]) {
            EMBER_INTERP_TRAP_THROW(TrapReason::BadCallTarget,
                "interpret_thin: CallScript slot out of range");
        }
        return ic.dispatch[slot];
    }
    if (in.op == ThinOp::CallIndirect) {
        const bool cross = (uint64_t(handle) >> 63) & 1;
        if (!cross) {
            // intra: dispatch[handle]
            if (handle < 0 || size_t(handle) >= ic.dispatch.size() || !ic.dispatch[handle]) {
                EMBER_INTERP_TRAP_THROW(TrapReason::BadCallTarget,
                    "interpret_thin: indirect handle out of range");
            }
            return ic.dispatch[handle];
        }
        // cross-module handle: extract mod_id + slot, validate
        // via the handle-records table. Mirrors emit_arm64's
        // emit_indirect_call cross path.
        if (!ic.handle_records) {
            EMBER_INTERP_TRAP_THROW(TrapReason::BadCallTarget,
                "interpret_thin: cross-module handle but no records table");
        }
        int64_t slot = handle & 0xFFFFFFFF;
        int64_t mod_id = (handle >> 32) & 0x7FFFFFFF;
        if (mod_id < 0 || size_t(mod_id) >= ic.handle_records->size()) {
            EMBER_INTERP_TRAP_THROW(TrapReason::BadCallTarget,
                "interpret_thin: cross-module mod_id out of range");
        }
        const InterpHandleRecord& rec = (*ic.handle_records)[mod_id];
        if (!rec.dispatch || slot >= rec.slot_count) {
            EMBER_INTERP_TRAP_THROW(TrapReason::BadCallTarget,
                "interpret_thin: cross-module slot out of range");
        }
        // allowlist bit test (mirrors emit_arm64)
        if (rec.allowlist && !rec.allowlist->empty()) {
            size_t byte_idx = size_t(slot) / 8;
            if (byte_idx >= rec.allowlist->size() ||
                !(((*rec.allowlist)[byte_idx] >> (slot % 8)) & 1)) {
                EMBER_INTERP_TRAP_THROW(TrapReason::BadCallTarget,
                    "interpret_thin: cross-module handle not in allowlist");
            }
        }
        if (slot < 0 || size_t(slot) >= rec.dispatch->size() || !(*rec.dispatch)[slot]) {
            EMBER_INTERP_TRAP_THROW(TrapReason::BadCallTarget,
                "interpret_thin: cross-module callee missing");
        }
        callee_dispatch = rec.dispatch;
        return (*rec.dispatch)[slot];
    }
    // CallCrossModule
    int32_t mod_id = in.meta.mod_id;
    int32_t slot = in.meta.slot;
    if (!ic.cross_module_tables ||
        mod_id < 0 || size_t(mod_id) >= ic.cross_module_tables->size()) {
        EMBER_INTERP_TRAP_THROW(TrapReason::BadCallTarget,
            "interpret_thin: cross-module mod_id out of range");
    }
    const InterpDispatch* tbl = (*ic.cross_module_tables)[mod_id];
    if (!tbl || slot < 0 || size_t(slot) >= tbl->size() || !(*tbl)[slot]) {
        EMBER_INTERP_TRAP_THROW(TrapReason::BadCallTarget,
            "interpret_thin: cross-module slot out of range");
    }
    callee_dispatch = tbl;
    return (*tbl)[slot];
}

// K1: the callee's declared word layout must match the call
// site's exactly (count, per-word class, slice element / struct
// identity, struct-return shape, lambda-body-ness) before any
// word is placed. A mismatch can only come from a handle whose
// target has another signature (or a malformed module); placing
// the words anyway forges slices / struct pointers / env ptrs.
static bool callee_fits(const CallWord* kinds, size_t n, const ThinInstr& in, bool ret_struct, bool caller_lambda,
                        const ThinFunction& callee, const StructLayoutTable* structs) {
    // the callee's words are compared with the call site's as they are made (nothing is stored)
    struct WordMatcher {
        const CallWord* kinds; size_t n; const StructLayoutTable* structs; size_t i = 0; bool ok = true;
        void push_back(const CallWord& w) {
            if (i >= n || !call_words_match(kinds[i], w, structs)) ok = false;
            ++i;
        }
    } wm{kinds, n, structs};
    for (const auto& p : callee.frame.params)
        if (p.ty) push_param_words(p.ty, structs, wm);
    if (!wm.ok || wm.i != n) return false;
    if (!call_rets_match(in.ret_type, ret_struct, callee, structs)) return false;
    // A lambda call passes {slot, env}: env is the hidden
    // first word. A lambda body reached through a plain
    // handle would take the caller's first argument as its
    // env pointer; a plain fn reached through a lambda
    // value would see the env pointer as an integer.
    return in.op != ThinOp::CallIndirect || caller_lambda == is_lambda_body(callee);
}

// Runs the callee. False: a `throw` in it that it did not catch goes to this invocation's catch block `catch_target` (the callee is gone then).
static bool run_callee(InterpCtx& ic, InterpCtx& callee_ic, uint32_t& catch_target) {
    if (ic.no_catch()) interpret_thin_impl(callee_ic);   // (nobody here to catch it: it goes on to the next frame up)
    else {
        InterpRun& run = ic.run;
        gc::GcFrameRecord* const gc_head = ic.ectx ? ic.ectx->gc_frame_head : nullptr;
        try {
            interpret_thin_impl(callee_ic);
        } catch (const InterpTrap& t) {
            // A script `throw` that the callee's catch stack didn't
            // handle propagates here. Check THIS invocation's catch
            // stack (mirrors the JIT's cross-frame longjmp-to-catch).
            // Only UnhandledThrow is catchable: runtime traps (bounds,
            // div-by-zero, stack overflow, budget, bad call target)
            // go to the host checkpoint in the JIT and must not be
            // recoverable by script code here either.
            if (t.reason != TrapReason::UnhandledThrow || !ic.ectx) throw;   // on to the next frame up
            // everything above this invocation is gone
            run.top = &ic;
            run.catches.resize(callee_ic.catch_base);
            ic.lits->depth = ic.lit_depth + 1;
            ic.ectx->gc_frame_head = gc_head;
            run.arena.rewind(callee_ic.arena_mark);
            const CatchEntry ce = run.catches.back();
            // Pop the context-level catch entry this TryCatch
            // pushed (Throw does the same for a same-frame catch).
            if (ic.ectx->catch_depth > 0) ic.ectx->catch_depth--;
            ic.ectx->call_depth = ce.saved_call_depth;
            // thrown_value was set by the callee's Throw (it
            // propagated up because the callee had no catch). Do
            // NOT overwrite it: the catch entry reads it.
            catch_target = ce.block_idx;
            run.catches.pop_back();
            return false;
        }
    }
    // depth-leave (mirrors emit_arm64's emit_depth_leave after a
    // script / indirect / cross-module call returns normally). The
    // increment is the DepthCheck before the call.
    if (ic.ectx && ic.ctx.emit_depth_checks && ic.ectx->call_depth > 0)
        ic.ectx->call_depth--;
    return true;
}

// A script function by the words of its arguments. False: see run_callee.
static bool run_script(InterpCtx& ic, const ThinInstr& in, MarshaledCall& mc, bool ret_struct, int64_t handle, bool caller_lambda,
                       InterpResult& cr, uint32_t& catch_target) {
    const InterpDispatch* callee_dispatch = nullptr;
    const ThinFunction* callee = resolve_callee(ic, in, handle, callee_dispatch);
    if (!callee_fits(mc.kinds.data(), mc.kinds.size(), in, ret_struct, caller_lambda, *callee, ic.structs())) {
        EMBER_INTERP_TRAP_THROW(TrapReason::BadCallTarget,
            "call-target signature mismatch: the callee's parameter/return "
            "layout does not match the call site");
    }
    InterpCtx& callee_ic = InterpCtx::enter(*callee, *callee_dispatch, ic.ctx, ic.ectx,
                                            ic.cross_module_tables, ic.handle_records,
                                            mc.struct_ret_dest, ic.run, interp_side_of(*callee, ic.ctx.use_gc_env, ic.run.no));
    place_params(callee_ic, mc.words.data(), mc.words.size());
    if (!run_callee(ic, callee_ic, catch_target)) return false;
    cr = callee_ic.result;
    callee_ic.leave();
    return true;
}

// ── decoded call sites ──
// The first call from a site finds out how its words travel and keeps that as a plan. A plan is never changed: when it no longer fits, another
// one takes its place (at most kMaxPlans, then the site goes the long way every time).
constexpr int kMaxPlans = 8;

} // namespace (anonymous)
// A native: found by its name once in every run (the host may bind it anew between two runs).
struct NativePlan {
    const NativeSig* sig = nullptr;
    void* fn = nullptr;
    enum Way : uint8_t { Ints, Typed } way = Typed;      // Ints: whole numbers in, a whole number or nothing out
    bool is_void = false;
    std::vector<NArgK> kinds;                            // one for each word
    mutable std::atomic<uint64_t> run{0};                // the run that last found the native like this
    bool same(const NativePlan& o) const { return sig == o.sig && fn == o.fn && way == o.way && is_void == o.is_void && kinds == o.kinds; }
};
// A script function: which frame slot of the callee each word goes to.
struct ScriptPlan {
    uint64_t callee_id = 0;                              // InterpSide::id of the callee this was made for
    struct Move { int32_t off; bool f32; };
    std::vector<Move> moves;
};
ThinFunction::InterpSide::InterpSide() { static std::atomic<uint64_t> next{0}; id = next.fetch_add(1, std::memory_order_relaxed) + 1; }
ThinFunction::InterpSide::~InterpSide() = default;
namespace {

static inline int64_t load8(const uint8_t* p) { int64_t v; std::memcpy(&v, __builtin_assume_aligned(p, 8), 8); return v; }
static inline double load8f(const uint8_t* p) { double v; std::memcpy(&v, __builtin_assume_aligned(p, 8), 8); return v; }
static inline void store8(uint8_t* p, int64_t v) { std::memcpy(__builtin_assume_aligned(p, 8), &v, 8); }
static inline void store8f(uint8_t* p, double v) { std::memcpy(__builtin_assume_aligned(p, 8), &v, 8); }

// Memory that is not one of the frame's own words: globals, list blocks, packed fields. It may lie at any address.
// (The module for browsers without WebAssembly reads an unaligned word byte by byte, so there the common aligned case is tried first.)
static inline int64_t load_any(const uint8_t* p) {
#if EMBER_WASM2JS
    if (__builtin_expect((uintptr_t(p) & 7) == 0, 1)) return load8(p);
#endif
    int64_t v; std::memcpy(&v, p, 8); return v;
}
static inline void store_any(uint8_t* p, int64_t v) {
#if EMBER_WASM2JS
    if (__builtin_expect((uintptr_t(p) & 7) == 0, 1)) { store8(p, v); return; }
#endif
    std::memcpy(p, &v, 8);
}

// A word of an argument (not an f32, which lies in a register as a double).
static inline int64_t arg_word(const uint8_t* fp, const uint8_t* g, const interp_bc::BcArg& a) { return load_any((a.global ? g : fp) + a.loc); }
static int64_t site_word(const uint8_t* fp, const uint8_t* g, const interp_bc::BcArg& a) {
    if (a.k != interp_bc::BcWord::F32) return arg_word(fp, g, a);
    const float f = float(load8f(fp + a.loc));
    uint32_t bits; std::memcpy(&bits, &f, 4);
    return int64_t(uint64_t(bits));
}
static void site_words(InterpArena& arena, const uint8_t* fp, const uint8_t* g, const interp_bc::BcArg* a, size_t n, MarshaledCall& mc) {
    static constexpr WordKind kind_of[] = {WordKind::Int, WordKind::F32, WordKind::F64, WordKind::SlicePtr, WordKind::SliceLen, WordKind::LamSlot, WordKind::LamEnv};
    mc.words.init(arena, n + 1);
    mc.kinds.init(arena, n + 1);
    for (size_t i = 0; i < n; ++i) { mc.words.push_back(site_word(fp, g, a[i])); mc.kinds.push_back({kind_of[size_t(a[i].k)], a[i].t}); }
}

// The plan for a native call, or null when it has to go the long way (run_native, which also has the traps).
static const NativePlan* plan_native(InterpCtx& ic, const ThinInstr& in, const interp_bc::BcSite& st, SitePlan& sp, const interp_bc::BcArg* args) {
    if (!ic.ctx.natives) return nullptr;
    auto it = ic.ctx.natives->find(in.meta.native_name);
    if (it == ic.ctx.natives->end() || !it->second.fn_ptr) return nullptr;
    const NativeSig& sig = it->second;
    std::unique_ptr<NativePlan> n(new NativePlan);
    n->sig = &sig;
    n->fn = sig.fn_ptr;
    size_t wi = 0;
    bool ints = true;
    for (const Type& p : sig.params) {
        const size_t need = (p.is_slice || p.is_lambda) ? 2 : 1;
        if (wi + need > st.n) return nullptr;
        for (size_t w = 0; w < need; ++w, ++wi) {
            const NArgK k = classify_native_arg(w == 0 ? &p : &type_i64(), 0).kind;
            const interp_bc::BcWord have = args[wi].k;
            // (the same word means the same value to both sides)
            if ((k == NArgK::F) != (have == interp_bc::BcWord::F32) || (k == NArgK::D) != (have == interp_bc::BcWord::F64)) return nullptr;
            ints &= k == NArgK::I;
            n->kinds.push_back(k);
        }
    }
    if (wi != st.n) return nullptr;
    const bool rf = sig.ret.is_float();
    n->is_void = sig.ret.is_void();
    const bool whole = !rf && !n->is_void && !sig.ret.is_slice && !sig.ret.is_lambda && sig.ret.array_len == 0 &&
                       !(sig.ret.prim == Prim::Void && !sig.ret.struct_name.empty());
    if (!rf && !n->is_void && !whole) return nullptr;
    if (st.ret != interp_bc::BcRet::None && (st.ret == interp_bc::BcRet::Int) != whole) return nullptr;
    n->way = ints && !rf && st.n <= 8 ? NativePlan::Ints : NativePlan::Typed;
    std::lock_guard<std::mutex> lk(ic.side->plans_mu);
    const NativePlan* old = sp.native.load(std::memory_order_acquire);
    if (old && old->same(*n)) { old->run.store(ic.run.no, std::memory_order_relaxed); return old; }
    if (sp.made.load(std::memory_order_relaxed) >= kMaxPlans) return nullptr;
    sp.made.fetch_add(1, std::memory_order_relaxed);
    n->run.store(ic.run.no, std::memory_order_relaxed);
    const NativePlan* made = n.get();
    ic.side->native_plans.push_back(std::move(n));
    sp.native.store(made, std::memory_order_release);
    return made;
}

template <class R, size_t... I>
static inline R call_words(void* fn, const uint8_t* fp, const uint8_t* g, const interp_bc::BcArg* a, std::index_sequence<I...>) {
    (void)fp; (void)g; (void)a;
    return reinterpret_cast<R (*)(decltype((void(I), int64_t()))...)>(fn)(arg_word(fp, g, a[I])...);
}
template <class R> static R call_ints(void* fn, const uint8_t* fp, const uint8_t* g, const interp_bc::BcArg* a, size_t n) {
    switch (n) {
    case 0: return call_words<R>(fn, fp, g, a, std::make_index_sequence<0>{});
    case 1: return call_words<R>(fn, fp, g, a, std::make_index_sequence<1>{});
    case 2: return call_words<R>(fn, fp, g, a, std::make_index_sequence<2>{});
    case 3: return call_words<R>(fn, fp, g, a, std::make_index_sequence<3>{});
    case 4: return call_words<R>(fn, fp, g, a, std::make_index_sequence<4>{});
    case 5: return call_words<R>(fn, fp, g, a, std::make_index_sequence<5>{});
    case 6: return call_words<R>(fn, fp, g, a, std::make_index_sequence<6>{});
    case 7: return call_words<R>(fn, fp, g, a, std::make_index_sequence<7>{});
    default: return call_words<R>(fn, fp, g, a, std::make_index_sequence<8>{});
    }
}

static void site_result(uint8_t* fp, int32_t a, const interp_bc::BcSite& st, int64_t i, double f) {
    switch (st.ret) {
    case interp_bc::BcRet::None: case interp_bc::BcRet::Pair: return;
    case interp_bc::BcRet::Int: store8(fp + a, interp_bc::apply_norm(i, st.ret_norm)); return;
    case interp_bc::BcRet::F32: store8f(fp + a, double(float(f))); return;
    case interp_bc::BcRet::F64: store8f(fp + a, f); return;
    }
}

// CALLN: [fp + a] = the native's result.
static void call_native_site(InterpCtx& ic, uint8_t* fp, const uint8_t* g, int32_t a, int32_t site) {
    const interp_bc::BcSite& st = ic.bc->sites[size_t(site)];
    const interp_bc::BcArg* args = ic.bc->args.data() + st.first;
    SitePlan& sp = ic.side->plans[size_t(site)];
    const NativePlan* pl = sp.native.load(std::memory_order_acquire);
    if (__builtin_expect(!pl || pl->run.load(std::memory_order_relaxed) != ic.run.no, 0))
        pl = plan_native(ic, ic.thf.blocks[st.src.block].instrs[st.src.instr], st, sp, args);
    NativeCallResult r;
    if (__builtin_expect(pl != nullptr, 1)) {
        if (pl->way == NativePlan::Ints) {
            if (pl->is_void) call_ints<void>(pl->fn, fp, g, args, st.n);
            else r.i = call_ints<int64_t>(pl->fn, fp, g, args, st.n);
        } else {
            const InterpArena::Mark mark = ic.run.arena.mark();
            ArenaVec<NativeArgVal> av;
            av.init(ic.run.arena, st.n + 1);
            for (size_t i = 0; i < st.n; ++i) {
                NativeArgVal v;
                v.kind = pl->kinds[i];
                if (v.kind == NArgK::D) { const int64_t w = arg_word(fp, g, args[i]); std::memcpy(&v.d, &w, 8); }
                else if (v.kind == NArgK::F) v.fl = float(load8f(fp + args[i].loc));
                else v.i = arg_word(fp, g, args[i]);
                av.push_back(v);
            }
            r = call_native(pl->fn, *pl->sig, av.data(), av.size());
            ic.run.arena.rewind(mark);
        }
        after_native(ic, pl->sig->name);
    } else {
        const InterpArena::Mark mark = ic.run.arena.mark();
        MarshaledCall mc;
        site_words(ic.run.arena, fp, g, args, st.n, mc);
        r = run_native(ic, ic.thf.blocks[st.src.block].instrs[st.src.instr], mc.words.data(), mc.words.size());
        ic.run.arena.rewind(mark);
    }
    site_result(fp, a, st, r.i, r.f);
}

// The plan for a call of `callee`, or null when its parameters are not plain words or do not fit (run_script then says so).
static const ScriptPlan* plan_script(InterpCtx& ic, const ThinInstr& in, const interp_bc::BcSite& st, SitePlan& sp, const interp_bc::BcArg* args,
                                     const ThinFunction& callee, const ThinFunction::InterpSide& cs) {
    if (sp.made.load(std::memory_order_relaxed) >= kMaxPlans || callee.frame.returns_struct_by_ptr) return nullptr;
    for (const auto& p : callee.frame.params)
        if (!p.ty || p.ty->array_len > 0 || is_byvalue_struct_type(p.ty)) return nullptr;
    const Type* cr = callee.ret_type;
    if (is_byvalue_struct_type(cr)) return nullptr;
    const interp_bc::BcRet has = !cr || cr->is_void() ? interp_bc::BcRet::None : interp_bc::is_pair_bc(cr) ? interp_bc::BcRet::Pair
                               : cr->is_float() ? interp_bc::BcRet::F64 : interp_bc::BcRet::Int;   // (F32 and F64 come back as the same double)
    const interp_bc::BcRet want = st.ret == interp_bc::BcRet::F32 ? interp_bc::BcRet::F64 : st.ret;
    if (want != interp_bc::BcRet::None && want != has) return nullptr;
    {
        std::vector<CallWord> kinds;
        static constexpr WordKind kind_of[] = {WordKind::Int, WordKind::F32, WordKind::F64, WordKind::SlicePtr, WordKind::SliceLen, WordKind::LamSlot, WordKind::LamEnv};
        for (size_t i = 0; i < st.n; ++i) kinds.push_back({kind_of[size_t(args[i].k)], args[i].t});
        if (!callee_fits(kinds.data(), kinds.size(), in, false, st.caller_lambda, callee, ic.structs())) return nullptr;
    }
    std::unique_ptr<ScriptPlan> n(new ScriptPlan);
    n->callee_id = cs.id;
    const int32_t fs = callee.frame.frame_size;
    for (const auto& p : callee.frame.params) {
        const bool two = p.ty->is_slice || p.ty->is_lambda, f32 = p.ty->is_float() && p.ty->prim == Prim::F32;
        if (!interp_bc::frame_slot_ok(fs, p.off, two ? 16 : f32 ? 4 : 8) || p.off % (f32 ? 4 : 8) != 0) return nullptr;
        n->moves.push_back({p.off, f32});
        if (two) n->moves.push_back({p.off + 8, false});
    }
    if (n->moves.size() != st.n) return nullptr;
    std::lock_guard<std::mutex> lk(ic.side->plans_mu);
    sp.made.fetch_add(1, std::memory_order_relaxed);
    const ScriptPlan* made = n.get();
    ic.side->script_plans.push_back(std::move(n));
    sp.script.store(made, std::memory_order_release);
    return made;
}

// CALLS: [fp + a] = the function's result. False: see run_callee.
static bool call_script_site(InterpCtx& ic, uint8_t* fp, const uint8_t* g, int32_t a, int32_t site, uint32_t& catch_target) {
    const interp_bc::BcSite& st = ic.bc->sites[size_t(site)];
    const interp_bc::BcArg* args = ic.bc->args.data() + st.first;
    SitePlan& sp = ic.side->plans[size_t(site)];
    auto in = [&]() -> const ThinInstr& { return ic.thf.blocks[st.src.block].instrs[st.src.instr]; };
    const InterpDispatch* callee_dispatch = &ic.dispatch;
    const ThinFunction* callee = nullptr;
    int64_t handle = 0;
    if (__builtin_expect(st.slot >= 0 && size_t(st.slot) < ic.dispatch.size(), 1)) callee = ic.dispatch[size_t(st.slot)];
    if (__builtin_expect(!callee, 0)) {
        handle = load8(fp + st.handle);
        callee = resolve_callee(ic, in(), handle, callee_dispatch);
    }
    const ThinFunction::InterpSide& cs = interp_side_of(*callee, ic.ctx.use_gc_env, ic.run.no);
    const ScriptPlan* pl = sp.script.load(std::memory_order_acquire);
    if (__builtin_expect(!pl || pl->callee_id != cs.id, 0)) pl = plan_script(ic, in(), st, sp, args, *callee, cs);
    if (__builtin_expect(pl != nullptr, 1)) {
        InterpCtx& callee_ic = InterpCtx::enter(*callee, *callee_dispatch, ic.ctx, ic.ectx, ic.cross_module_tables, ic.handle_records, nullptr, ic.run, cs);
        uint8_t* const to = reinterpret_cast<uint8_t*>(callee_ic.vraw);
        const ScriptPlan::Move* m = pl->moves.data();
        for (uint32_t i = 0; i < st.n; ++i) {
            if (__builtin_expect(m[i].f32, 0)) { const float f = float(load8f(fp + args[i].loc)); std::memcpy(to + m[i].off, &f, 4); }
            else store8(to + m[i].off, arg_word(fp, g, args[i]));
        }
        if (!run_callee(ic, callee_ic, catch_target)) return false;
        const InterpResult& r = callee_ic.result;
        if (st.ret == interp_bc::BcRet::Pair) { store8(fp + a, r.slice_ptr); store8(fp + a + 8, r.slice_len); }
        else site_result(fp, a, st, r.i, r.f);
        callee_ic.leave();
        return true;
    }
    const InterpArena::Mark mark = ic.run.arena.mark();
    MarshaledCall mc;
    site_words(ic.run.arena, fp, g, args, st.n, mc);
    InterpResult r;
    const bool done = run_script(ic, in(), mc, false, handle, st.caller_lambda, r, catch_target);
    ic.run.arena.rewind(mark);
    if (!done) return false;
    if (st.ret == interp_bc::BcRet::Pair) { store8(fp + a, r.slice_ptr); store8(fp + a + 8, r.slice_len); }
    else site_result(fp, a, st, r.i, r.f);
    return true;
}

// ─── canonical single-instruction & terminator fallback handlers ───
static void exec_fallback_instr(InterpCtx& ic, const ThinInstr& in,
                                uint32_t& catch_target, bool& have_catch_target) {
    switch (in.op) {

            // ── constants ──
            case ThinOp::ConstInt:
                ic.write_int_dst(in.dst, in.meta.frame_off, in.meta.type, in.imm.i);
                break;
            case ThinOp::ConstBool:
                ic.write_int_dst(in.dst, in.meta.frame_off, in.meta.type, in.imm.i ? 1 : 0);
                break;
            case ThinOp::ConstFloat: {
                bool is_f32 = (in.meta.is_f32 != 0);
                double v = is_f32 ? double(float(in.imm.f)) : in.imm.f;
                ic.write_float_dst(in.dst, in.meta.frame_off, in.meta.type, v);
                break;
            }
            case ThinOp::ConstStringRef:
            case ThinOp::StringDecrypt: {
                int64_t len = 0;
                uint8_t* dst = make_literal(ic, in, len);
                ic.write_slice_dst(in.dst, in.meta.frame_off, in.meta.type, intptr_t(dst), len);
                break;
            }

            // ── moves / memory ──
            case ThinOp::Move: {
                const Type* ty = in.meta.type ? in.meta.type : nullptr;
                // recover src1's type if not stamped
                { if (!ty) ty = ic.vi(in.src1).type; }
                if (ty && ty->is_float()) {
                    ic.write_float_dst(in.dst, in.meta.frame_off, ty, ic.read_float_vreg(in.src1));
                } else if (ty && (ty->is_slice || ty->is_lambda)) {
                    int64_t ptr, len; ic.read_slice_vreg(in.src1, ptr, len);
                    ic.write_slice_dst(in.dst, in.meta.frame_off, ty, ptr, len);
                } else {
                    ic.write_int_dst(in.dst, in.meta.frame_off, ty, ic.read_int_vreg(in.src1));
                }
                break;
            }
            case ThinOp::LoadFrame: {
                const Type* ty = in.meta.type;
                if (in.src1 != 0) {
                    // computed-address load: base ptr in src1, disp = field_off.
                    int64_t base = ic.read_int_vreg(in.src1);
                    uint8_t* p = reinterpret_cast<uint8_t*>(intptr_t(base)) + in.meta.field_off;
                    if (ty && ty->is_float()) {
                        double v;
                        if (ty->prim == Prim::F32) { float f; std::memcpy(&f, p, 4); v = double(f); }
                        else { std::memcpy(&v, p, 8); }
                        ic.write_float_dst(in.dst, in.meta.frame_off, ty, v);
                    } else if (ty && (ty->is_slice || ty->is_lambda)) {
                        int64_t ptr, len; std::memcpy(&ptr, p, 8); std::memcpy(&len, p + 8, 8);
                        ic.write_slice_dst(in.dst, in.meta.frame_off, ty, ptr, len);
                    } else {
                        int64_t v = 0;
                        for (int b = 0; b < in.meta.width; ++b)
                            v = int64_t(uint64_t(v) | (uint64_t(p[b]) << (8 * b)));
                        v = normalize_int(v, ty);
                        ic.write_int_dst(in.dst, in.meta.frame_off, ty, v);
                    }
                    break;
                }
                // Ordinary frame load: the result is a SNAPSHOT of the slot at
                // this point (K4 / F121). meta.frame_off is the variable's own
                // (mutable) slot; homing the result there made the value change
                // when the variable was written later while it was still live
                // (`y + (y = 5)`, `take2(s, (s = t))`), unlike the JIT's private
                // homes. The snapshot lives in the value table and nothing is
                // stored back to the slot (an 8-byte store into a packed narrow
                // field would clobber its neighbours).
                //
                // Exception (R1): under precise GC (use_gc_env) a lambda's env
                // word is only a GC root while it sits in a frame slot listed in
                // gc_ptr_frame_offs, and the value table is not scanned. Keep a
                // lambda load, or a plain word load of a slot that is itself a
                // GC root (never a neighbour of one: an i64 next to a `*T`
                // local is an ordinary snapshot), homed at the variable's
                // (rooted) slot. This matches x64, which gives such defs no
                // private home, and ARM64 (same rule). Both words of a pair
                // follow the slot together. thin_lower guarantees the slot is
                // not written while such a value is live (R2: it copies the
                // value to a rooted __argsnap$ temp first).
                if (ty && ty->is_float()) {
                    double v = (ty->prim == Prim::F32) ? double(ic.frame.load_f32(in.meta.frame_off))
                                                       : ic.frame.load_f64(in.meta.frame_off);
                    ic.write_float_dst(in.dst, 0, ty, v);
                    break;
                }
                if (ty && (ty->is_slice || ty->is_lambda)) {
                    int64_t ptr = ic.frame.load64(in.meta.frame_off);
                    int64_t len = ic.frame.load64(in.meta.frame_off + 8);
                    const bool rooted = ic.ctx.use_gc_env &&
                        (ty->is_lambda || ic.gc_root_slot(in.meta.frame_off + 8));
                    ic.write_slice_dst(in.dst, rooted ? in.meta.frame_off : 0, ty, ptr, len);
                    break;
                }
                int64_t raw = ic.frame.load64(in.meta.frame_off);
                const bool rooted = ic.ctx.use_gc_env && in.meta.frame_off != 0 &&
                    ic.gc_root_slot(in.meta.frame_off);
                if (rooted && in.dst != 0) {
                    // homed at the rooted slot (no store back: see above)
                    ic.set_homed(in.dst, in.meta.frame_off, ty);
                    // keep vraw[dst]: a pair consumer of dst-1 reads its second
                    // word from the pair's own snapshot here (the emitters read both
                    // words from the pair home); scalar reads use the home first.
                    break;
                }
                ic.write_int_dst(in.dst, 0, ty, normalize_int(raw, ty));
                break;
            }
            case ThinOp::StoreFrame: {
                const Type* ty = in.meta.type ? in.meta.type : nullptr;
                { if (!ty) ty = ic.vi(in.src1).type; }
                if (in.src2 != 0) {
                    // computed-address store: [src2-ptr + frame_off] = src1
                    int64_t base = ic.read_int_vreg(in.src2);
                    uint8_t* p = reinterpret_cast<uint8_t*>(intptr_t(base)) + in.meta.frame_off;
                    if (ty && ty->is_float()) {
                        double d = ic.read_float_vreg(in.src1);
                        if (ty->prim == Prim::F32) { float f = float(d); std::memcpy(p, &f, 4); }
                        else { std::memcpy(p, &d, 8); }
                    } else if (ty && (ty->is_slice || ty->is_lambda)) {
                        int64_t ptr, len; ic.read_slice_vreg(in.src1, ptr, len);
                        std::memcpy(p, &ptr, 8); std::memcpy(p + 8, &len, 8);
                    } else {
                        int64_t val = normalize_int(ic.read_int_vreg(in.src1), ty);
                        int32_t w = in.meta.width;
                        for (int b = 0; b < w; ++b) p[b] = uint8_t(uint64_t(val) >> (8 * b));
                    }
                    break;
                }
                // The stored local's slot never becomes src1's home (K4 /
                // F121): src1 was just read through read_*_vreg, and that same
                // read keeps returning its value. Re-homing src1 onto the
                // (mutable) slot made an already-evaluated assignment value
                // change when the local was written again (`(a = 5) + (a = 7)`)
                // and, for an exact-width narrow field, re-read 8 bytes of the
                // packed field plus its neighbours as the value.
                if (ty && ty->is_float()) {
                    double d = ic.read_float_vreg(in.src1);
                    if (ty->prim == Prim::F32) ic.frame.store_f32(in.meta.frame_off, float(d));
                    else                       ic.frame.store_f64(in.meta.frame_off, d);
                    break;
                }
                if (ty && (ty->is_slice || ty->is_lambda)) {
                    int64_t ptr, len; ic.read_slice_vreg(in.src1, ptr, len);
                    ic.frame.store64(in.meta.frame_off, ptr);
                    ic.frame.store64(in.meta.frame_off + 8, len);
                    // R1 (docs/spec/MEMORY_AND_GC.md): a StoreFrame never
                    // re-homes its source, matching x64. A lambda source is
                    // already homed at a rooted slot (its LoadFrame, below, or
                    // the thin_lower __argsnap$ temp), and ARM64's
                    // adopt_home_if_unhomed only ever adopts non-GC scalars.
                    break;
                }
                int64_t val = normalize_int(ic.read_int_vreg(in.src1), ty);
                if (in.meta.field_off != 0) {
                    // exact-width store (aggregate field). Mirrors emit_arm64's
                    // StoreFrame field_off!=0 path (store_x9_elem at frame_off).
                    ic.frame.store_int(in.meta.frame_off, in.meta.width, val);
                } else {
                    ic.frame.store64(in.meta.frame_off, val);
                    // K4: a StoreFrame never re-homes its source; an unhomed
                    // source keeps its value-table snapshot (rooting is the
                    // slot's content, and the GC is non-moving).
                }
                break;
            }
            case ThinOp::StoreAddr: {
                // [src2 + meta.frame_off] = src1 (indirect store). Mirrors
                // emit_arm64 StoreAddr.
                const Type* ty = in.meta.type ? in.meta.type : nullptr;
                { if (!ty) ty = ic.vi(in.src1).type; }
                int64_t base = ic.read_int_vreg(in.src2);
                uint8_t* p = reinterpret_cast<uint8_t*>(intptr_t(base)) + in.meta.frame_off;
                if (ty && ty->is_float()) {
                    double d = ic.read_float_vreg(in.src1);
                    if (ty->prim == Prim::F32) { float f = float(d); std::memcpy(p, &f, 4); }
                    else { std::memcpy(p, &d, 8); }
                } else if (ty && (ty->is_slice || ty->is_lambda)) {
                    int64_t ptr, len; ic.read_slice_vreg(in.src1, ptr, len);
                    std::memcpy(p, &ptr, 8); std::memcpy(p + 8, &len, 8);
                } else {
                    int64_t val = normalize_int(ic.read_int_vreg(in.src1), ty);
                    int32_t w = in.meta.width;
                    for (int b = 0; b < w; ++b) p[b] = uint8_t(uint64_t(val) >> (8 * b));
                }
                break;
            }
            case ThinOp::LoadGlobal: {
                const Type* ty = in.meta.type;
                int64_t gbase = ic.ctx.globals_base;
                const uint8_t* gp = reinterpret_cast<const uint8_t*>(intptr_t(gbase)) + in.meta.addend;
                if (ty && (ty->is_slice || ty->is_lambda)) {
                    int64_t ptr, len;
                    std::memcpy(&ptr, gp, 8); std::memcpy(&len, gp + 8, 8);
                    if (ty->is_slice) ptr += gbase;  // relative -> absolute (mirrors emit_arm64)
                    ic.write_slice_dst(in.dst, in.meta.frame_off, ty, ptr, len);
                    break;
                }
                if (ty && ty->is_float()) {
                    double v;
                    if (ty->prim == Prim::F32) { float f; std::memcpy(&f, gp, 4); v = double(f); }
                    else { std::memcpy(&v, gp, 8); }
                    ic.write_float_dst(in.dst, in.meta.frame_off, ty, v);
                    break;
                }
                // Read exactly the field's width: a packed narrow field at the
                // end of the globals block must not read past it.
                const int32_t w = (in.meta.width > 0 && in.meta.width < 8) ? in.meta.width : 8;
                uint64_t u = 0;
                for (int b = 0; b < w; ++b) u |= uint64_t(gp[b]) << (8 * b);
                int64_t v = normalize_int(int64_t(u), ty);
                ic.write_int_dst(in.dst, in.meta.frame_off, ty, v);
                break;
            }
            case ThinOp::StoreGlobal: {
                const Type* ty = in.meta.type ? in.meta.type : nullptr;
                { if (!ty) ty = ic.vi(in.src1).type; }
                int64_t gbase = ic.ctx.globals_base;
                uint8_t* gp = reinterpret_cast<uint8_t*>(intptr_t(gbase)) + in.meta.addend;
                if (ty && ty->is_float()) {
                    double d = ic.read_float_vreg(in.src1);
                    if (ty->prim == Prim::F32) { float f = float(d); std::memcpy(gp, &f, 4); }
                    else { std::memcpy(gp, &d, 8); }
                    break;
                }
                if (ty && (ty->is_slice || ty->is_lambda)) {
                    // RC40(2) / K2: without the instruction's own type the
                    // rebase is ambiguous (a top-level slice global stores
                    // word0 base-relative, words embedded in an aggregate are
                    // absolute, and the lowering always stamps the type).
                    // Fail closed, as the ARM64 emitter does (compile error),
                    // instead of guessing absolute from the source's type.
                    if (!in.meta.type) {
                        EMBER_INTERP_TRAP_THROW(TrapReason::IllegalInstruction,
                            "interpret_thin: StoreGlobal of a slice/lambda pair has no type");
                    }
                    int64_t ptr, len; ic.read_slice_vreg(in.src1, ptr, len);
                    // K2: only a slice-TYPED StoreGlobal (a top-level slice
                    // global) stores word0 base-relative; mirrors LoadGlobal,
                    // which rebases only slice-typed loads. The rebase is keyed
                    // on the instruction's own type, never on the source vreg's
                    // inferred type: slice words embedded in a global aggregate
                    // are ABSOLUTE and are written as two plain i64 words.
                    if (in.meta.type && in.meta.type->is_slice) ptr -= gbase;  // absolute -> relative
                    std::memcpy(gp, &ptr, 8); std::memcpy(gp + 8, &len, 8);
                    break;
                }
                int64_t val = normalize_int(ic.read_int_vreg(in.src1), ty);
                // Store exactly the field's width (an 8-byte store into a
                // packed i32/u8 field clobbers its neighbours).
                const int32_t w = (in.meta.width > 0 && in.meta.width < 8) ? in.meta.width : 8;
                for (int b = 0; b < w; ++b) gp[b] = uint8_t(uint64_t(val) >> (8 * b));
                break;
            }
            case ThinOp::CopyBytes: {
                // Copy meta.len bytes. Representation (mirrors emit_arm64):
                //   meta.field_off = SOURCE offset; meta.frame_off = DEST offset.
                //   in.dst (vreg) != 0 -> dest = [vreg-ptr + 0] (a runtime ptr).
                //   meta.base_kind == GlobalsBase -> one side is in the globals.
                const int32_t len = in.meta.len;
                const bool dst_is_vreg = (in.dst != 0);
                const bool global = (in.meta.base_kind == AbsFixup::GlobalsBase);
                const bool src_is_global = global && (dst_is_vreg || in.src1 == 0);
                const bool dst_is_global = global && !dst_is_vreg && in.src1 != 0;
                const void* src_p = nullptr;
                void* dst_p = nullptr;
                if (dst_is_vreg) {
                    int64_t dptr = ic.read_int_vreg(in.dst);
                    dst_p = reinterpret_cast<void*>(intptr_t(dptr));
                } else if (dst_is_global) {
                    dst_p = reinterpret_cast<uint8_t*>(intptr_t(ic.ctx.globals_base)) + in.meta.frame_off;
                } else {
                    dst_p = ic.frame.addr(in.meta.frame_off);
                }
                // src1 is NEVER a pointer operand for CopyBytes: copy_frame_global
                // sets it to the sentinel 1 to mark "the DEST is the global side"
                // (see thin_lower.cpp). Reading it as a vreg made the source
                // address 0, so `g = make_struct();` copied from linear-memory
                // address 0 into the global (WASM) / dereferenced null (native).
                if (src_is_global) {
                    src_p = reinterpret_cast<const uint8_t*>(intptr_t(ic.ctx.globals_base)) + in.meta.field_off;
                } else {
                    src_p = ic.frame.addr(in.meta.field_off);
                }
                if (len > 0) std::memmove(dst_p, src_p, size_t(len));
                break;
            }

            // ── integer arithmetic ──
            case ThinOp::Add: case ThinOp::Sub: case ThinOp::Mul:
            case ThinOp::And: case ThinOp::Or: case ThinOp::Xor:
            case ThinOp::Shl: case ThinOp::Shr: {
                const Type* ty = in.meta.type;
                bool is_unsigned = in.meta.is_unsigned != 0;
                int64_t a = ic.read_int_vreg(in.src1);
                int64_t b = (in.src2 == 0) ? in.imm.i : ic.read_int_vreg(in.src2);
                int64_t r = 0;
                switch (in.op) {
                // Two's-complement wrap (mirrors the JIT's add/sub/mul);
                // computed unsigned so i64 overflow is not C++ UB.
                case ThinOp::Add: r = int64_t(uint64_t(a) + uint64_t(b)); break;
                case ThinOp::Sub: r = int64_t(uint64_t(a) - uint64_t(b)); break;
                case ThinOp::Mul: r = int64_t(uint64_t(a) * uint64_t(b)); break;
                case ThinOp::And: r = a & b; break;
                case ThinOp::Or:  r = a | b; break;
                case ThinOp::Xor: r = a ^ b; break;
                case ThinOp::Shl: r = int64_t(uint64_t(a) << (b & 63)); break;
                case ThinOp::Shr:
                    r = is_unsigned ? int64_t(uint64_t(a) >> (b & 63))
                                    : (a >> (b & 63));
                    break;
                default: break;
                }
                ic.write_int_dst(in.dst, in.meta.frame_off, ty, r);
                break;
            }
            case ThinOp::Div: case ThinOp::Mod: {
                bool is_unsigned = in.meta.is_unsigned != 0;
                int64_t a = ic.read_int_vreg(in.src1);
                int64_t b = (in.src2 == 0) ? in.imm.i : ic.read_int_vreg(in.src2);
                // D3: signed division works at the operand width. Normalize both
                // operands to the type (a literal divisor / an IR constant can be
                // non-canonical), then MIN_w / -1 is the overflow case.
                const Type* dty = in.meta.type;
                if (!is_unsigned) { a = normalize_int(a, dty); b = normalize_int(b, dty); }
                // div-by-zero guard (mirrors emit_arm64's emit_int_divmod_instr)
                if (b == 0) {
                    InterpTrap dt(TrapReason::DivByZero, "integer division by zero");
                    dt.n_ops = 2; dt.ops[0] = a; dt.ops[1] = b;   // GA-DIAG-04
                    dt.ops_unsigned = is_unsigned;
                    throw dt;
                }
                // signed overflow guard: MIN_w / -1 and MIN_w % -1 (every width)
                if (!is_unsigned && b == -1) {
                    const int dbits = (dty && dty->is_int()) ? int_bits(dty) : 64;
                    const int64_t minw = dbits >= 64 ? INT64_MIN : -(int64_t(1) << (dbits - 1));
                    if (a == minw) {
                        InterpTrap dt(TrapReason::DivOverflow, "signed division overflow");
                        dt.n_ops = 2; dt.ops[0] = a; dt.ops[1] = b;   // GA-DIAG-04
                        throw dt;
                    }
                }
                int64_t r;
                if (in.op == ThinOp::Div) {
                    r = is_unsigned ? int64_t(uint64_t(a) / uint64_t(b)) : (a / b);
                } else {
                    r = is_unsigned ? int64_t(uint64_t(a) % uint64_t(b)) : (a % b);
                }
                ic.write_int_dst(in.dst, in.meta.frame_off, in.meta.type, r);
                break;
            }
            case ThinOp::Neg: {
                int64_t a = ic.read_int_vreg(in.src1);
                ic.write_int_dst(in.dst, in.meta.frame_off, in.meta.type,
                                 int64_t(uint64_t(0) - uint64_t(a)));  // wraps INT64_MIN
                break;
            }
            case ThinOp::Not: {
                // logical not: (x == 0) ? 1 : 0
                int64_t a = ic.read_int_vreg(in.src1);
                const Type* resty = in.meta.type ? in.meta.type : &type_bool();
                ic.write_int_dst(in.dst, in.meta.frame_off, resty, (a == 0) ? 1 : 0);
                break;
            }
            case ThinOp::BitNot: {
                int64_t a = ic.read_int_vreg(in.src1);
                ic.write_int_dst(in.dst, in.meta.frame_off, in.meta.type, ~a);
                break;
            }

            // ── float arithmetic ──
            case ThinOp::FAdd: case ThinOp::FSub: case ThinOp::FMul:
            case ThinOp::FDiv: case ThinOp::FMod: {
                bool is_f32 = (in.meta.is_f32 != 0);
                double a = ic.read_float_vreg(in.src1);
                double b = (in.src2 == 0) ? in.imm.f : ic.read_float_vreg(in.src2);
                if (is_f32) { a = double(float(a)); b = double(float(b)); }
                double r = 0.0;
                switch (in.op) {
                case ThinOp::FAdd: r = a + b; break;
                case ThinOp::FSub: r = a - b; break;
                case ThinOp::FMul: r = a * b; break;
                case ThinOp::FDiv: r = a / b; break;
                case ThinOp::FMod: r = std::fmod(a, b); break;  // portable overloaded form
                default: break;
                }
                if (is_f32) r = double(float(r));
                ic.write_float_dst(in.dst, in.meta.frame_off, in.meta.type, r);
                break;
            }

            // ── compare -> bool ──
            case ThinOp::Cmp: {
                const Type* ty = in.meta.type;
                bool is_float = (in.meta.is_f32 != 0) || (ty && ty->is_float());
                uint8_t pred = in.meta.cmp;  // 0=Eq..5=Ge
                bool result_bool = false;
                if (is_float) {
                    double a = ic.read_float_vreg(in.src1);
                    double b = (in.src2 == 0) ? in.imm.f : ic.read_float_vreg(in.src2);
                    // NaN handling: < <= > >= == are FALSE on NaN; != is TRUE
                    // (mirrors emit_arm64's mi/ls/etc. condition mapping).
                    bool nan = std::isnan(a) || std::isnan(b);
                    switch (pred) {
                    case 0: result_bool = nan ? false : (a == b); break;  // Eq
                    case 1: result_bool = nan ? true  : (a != b); break;  // Neq
                    case 2: result_bool = nan ? false : (a <  b); break;  // Lt
                    case 3: result_bool = nan ? false : (a <= b); break;  // Le
                    case 4: result_bool = nan ? false : (a >  b); break;  // Gt
                    case 5: result_bool = nan ? false : (a >= b); break;  // Ge
                    default: break;
                    }
                } else {
                    bool is_unsigned = in.meta.is_unsigned != 0;
                    int64_t a = ic.read_int_vreg(in.src1);
                    int64_t b = (in.src2 == 0) ? in.imm.i : ic.read_int_vreg(in.src2);
                    if (is_unsigned) {
                        uint64_t ua = uint64_t(a), ub = uint64_t(b);
                        switch (pred) {
                        case 0: result_bool = ua == ub; break;
                        case 1: result_bool = ua != ub; break;
                        case 2: result_bool = ua <  ub; break;
                        case 3: result_bool = ua <= ub; break;
                        case 4: result_bool = ua >  ub; break;
                        case 5: result_bool = ua >= ub; break;
                        default: break;
                        }
                    } else {
                        switch (pred) {
                        case 0: result_bool = a == b; break;
                        case 1: result_bool = a != b; break;
                        case 2: result_bool = a <  b; break;
                        case 3: result_bool = a <= b; break;
                        case 4: result_bool = a >  b; break;
                        case 5: result_bool = a >= b; break;
                        default: break;
                        }
                    }
                }
                const Type* resty = in.meta.type ? in.meta.type : &type_bool();
                ic.write_int_dst(in.dst, in.meta.frame_off, resty, result_bool ? 1 : 0);
                break;
            }

            // ── short-circuit logical ──
            case ThinOp::LAnd: case ThinOp::LOr: {
                // ThinIR is three-address: src1/src2 are already-evaluated
                // vregs (no side effects to skip). So a plain logical op is
                // correct (mirrors emit_arm64's emit_logical value).
                bool a = ic.read_int_vreg(in.src1) != 0;
                bool b = ic.read_int_vreg(in.src2) != 0;
                bool r = (in.op == ThinOp::LAnd) ? (a && b) : (a || b);
                const Type* resty = in.meta.type ? in.meta.type : &type_bool();
                ic.write_int_dst(in.dst, in.meta.frame_off, resty, r ? 1 : 0);
                break;
            }

            // ── cast ──
            case ThinOp::Cast: {
                const Type* from = nullptr;
                from = ic.vi(in.src1).type;
                const Type* to = in.meta.type;
                if (!from) from = to;
                bool from_int = from && from->is_int() && !from->is_fn_handle && from->struct_name.empty();
                bool to_int = to && to->is_int() && !to->is_fn_handle && to->struct_name.empty();
                // same type: just move
                if (from && to && from->same(*to)) {
                    ic.write_int_dst(in.dst, in.meta.frame_off, to, ic.read_int_vreg(in.src1));
                    break;
                }
                // int -> int (width change): normalize to target width
                if (from_int && to_int) {
                    int64_t v = ic.read_int_vreg(in.src1);
                    // normalize to the FROM width first (mirrors emit_arm64's
                    // normalize_x9(from) before the convert), then to the TO width
                    v = normalize_int(v, from);
                    v = normalize_int(v, to);
                    ic.write_int_dst(in.dst, in.meta.frame_off, to, v);
                    break;
                }
                // float -> float (f32<->f64)
                if (from && to && from->is_float() && to->is_float()) {
                    double v = ic.read_float_vreg(in.src1);
                    ic.write_float_dst(in.dst, in.meta.frame_off, to, v);
                    break;
                }
                // int -> float, signed and unsigned sources: ONE rounding to
                // nearest even (scvtf/ucvtf, cvtsi2ss/sd with the u64 fix-up,
                // WASM f32.convert_i64_*). The source is normalized to its
                // width first, so u8..u32 are zero-extended and i8..i32
                // sign-extended; only u64 reads the full pattern as unsigned.
                // The f32 value widened back to double is exact, so the
                // narrowing inside write_float_dst is a no-op.
                if (from_int && to && to->is_float()) {
                    const int64_t v = normalize_int(ic.read_int_vreg(in.src1), from);
                    const bool u64src = from->is_uint() && from->byte_size() >= 8;
                    const bool f32 = to->prim == Prim::F32;
                    double d;
                    if (u64src) d = f32 ? double(numconv::u64_to_f32(uint64_t(v))) : numconv::u64_to_f64(uint64_t(v));
                    else        d = f32 ? double(numconv::i64_to_f32(v))           : numconv::i64_to_f64(v);
                    ic.write_float_dst(in.dst, in.meta.frame_off, to, d);
                    break;
                }
                // float -> int: saturating at the TARGET width, signed and
                // unsigned (D4; one shared table, numconv::f64_to_int_sat).
                if (from && from->is_float() && to_int) {
                    double v = ic.read_float_vreg(in.src1);
                    int64_t r = numconv::f64_to_int_sat(v, int_bits(to), to->is_uint());
                    ic.write_int_dst(in.dst, in.meta.frame_off, to, r);
                    break;
                }
                EMBER_INTERP_TRAP_THROW(TrapReason::IllegalInstruction,
                    "interpret_thin: invalid cast");
                break;
            }

            // ── calls ──
            case ThinOp::CallNative:
            case ThinOp::CallScript:
            case ThinOp::CallIndirect:
            case ThinOp::CallCrossModule: {
                // Does this call return a struct by ptr? (Mirrors emit_arm64's
                // ret_struct check — registered struct or fixed-array return.)
                bool ret_struct = is_registered_struct(in.ret_type, ic.structs()) ||
                                  (in.ret_type && in.ret_type->array_len > 0);
                const InterpArena::Mark call_mark = ic.run.arena.mark();   // the call's words live in the arena until the call is done
                MarshaledCall mc;
                mc.words.init(ic.run.arena, in.args.size() + 2);
                mc.kinds.init(ic.run.arena, in.args.size() + 2);
                marshal_call_args(ic, in, ret_struct, mc);

                if (in.op == ThinOp::CallNative) {
                    const NativeCallResult ncr = run_native(ic, in, mc.words.data(), mc.words.size());
                    ic.run.arena.rewind(call_mark);
                    // place the result
                    if (in.dst != 0 && !ret_struct) {
                        if (in.ret_type && in.ret_type->is_float()) {
                            ic.write_float_dst(in.dst, in.meta.frame_off, in.ret_type, ncr.f);
                        } else if (in.ret_type && (in.ret_type->is_slice || in.ret_type->is_lambda)) {
                            // native slice return: the result is {ptr, len} in 2
                            // words, but call_native_typed returns a single int64_t.
                            // Slice-returning natives are not in the standard set;
                            // treat the int result as the ptr. This case is not
                            // exercised by the tests.
                            ic.write_int_dst(in.dst, in.meta.frame_off, in.ret_type, ncr.i);
                        } else if (!in.ret_type || !in.ret_type->is_void()) {
                            ic.write_int_dst(in.dst, in.meta.frame_off, in.ret_type, ncr.i);
                        }
                    }
                    break;
                }

                // CallScript / CallIndirect / CallCrossModule: recursive interpret.
                int64_t handle = 0;
                bool caller_lambda = false;
                if (in.op == ThinOp::CallIndirect) {
                    // the handle is in src1 (validated by the preceding CallTargetGuard)
                    handle = ic.read_int_vreg(in.src1);
                    const Type* cty = ic.vi(in.src1).type;
                    caller_lambda = cty && cty->is_lambda;
                }
                InterpResult cr;
                have_catch_target = !run_script(ic, in, mc, ret_struct, handle, caller_lambda, cr, catch_target);
                ic.run.arena.rewind(call_mark);
                if (have_catch_target) break;
                // place the callee's result into the caller's dst vreg
                if (in.dst != 0 && !ret_struct) {
                    if (in.ret_type && in.ret_type->is_float()) {
                        ic.write_float_dst(in.dst, in.meta.frame_off, in.ret_type, cr.f);
                    } else if (in.ret_type && (in.ret_type->is_slice || in.ret_type->is_lambda)) {
                        ic.write_slice_dst(in.dst, in.meta.frame_off, in.ret_type, cr.slice_ptr, cr.slice_len);
                    } else if (!in.ret_type || !in.ret_type->is_void()) {
                        ic.write_int_dst(in.dst, in.meta.frame_off, in.ret_type, cr.i);
                    }
                } else if (ret_struct && in.dst != 0) {
                    // struct-by-ptr: the callee wrote through mc.struct_ret_dest.
                    // Record the dst's frame_off as the dest slot (mirrors
                    // emit_arm64's ret_struct dst handling).
                    int32_t afo0 = in.arg_frame_offs.empty() ? -1 : in.arg_frame_offs[0];
                    VReg a0 = in.args.empty() ? 0 : in.args[0];
                    if (a0 == 0 && afo0 != -1) {
                        ic.set_homed(in.dst, afo0, in.ret_type);
                    } else {
                        ic.set_homed(in.dst, 0, in.ret_type);
                    }
                }
                break;
            }

            // ── addresses / aggregates ──
            case ThinOp::FieldAddr: {
                // element address = frame_base + (frame_off + field_off)
                int32_t addr_off = in.meta.frame_off + in.meta.field_off;
                int64_t addr = intptr_t(ic.frame.addr(addr_off));
                const Type* ty = in.meta.type ? in.meta.type : &type_i64();
                ic.write_int_dst(in.dst, in.meta.frame_off, ty, addr);
                break;
            }
            case ThinOp::IndexAddr: {
                // addr = base + index*width. src1=base, src2=index (or imm).
                int32_t width = in.meta.width;
                int64_t idx = (in.src2 == 0) ? in.imm.i : ic.read_int_vreg(in.src2);
                int64_t scaled = int64_t(uint64_t(idx) * uint64_t(int64_t(width)));
                int64_t base;
                // base: slice ptr (src1 is slice), vreg-held address, global, or local
                if (in.src1 != 0) {
                    const Type* sty = ic.vi(in.src1).type;
                    if (sty && (sty->is_slice || sty->is_lambda)) {
                        int64_t ptr, len; ic.read_slice_vreg(in.src1, ptr, len);
                        base = ptr;
                    } else {
                        base = ic.read_int_vreg(in.src1);
                    }
                } else if (in.meta.base_kind == AbsFixup::GlobalsBase) {
                    base = ic.ctx.globals_base + int64_t(int32_t(in.meta.addend));
                } else {
                    // local fixed-array base at meta.frame_off (the BACKING ARRAY
                    // base, NOT the dst's spill slot — mirrors emit_arm64).
                    base = intptr_t(ic.frame.addr(in.meta.frame_off));
                }
                int64_t addr = int64_t(uint64_t(base) + uint64_t(scaled));
                // Pin the dst with a FRESH meta (frame_off=0) so the address
                // result does NOT overwrite the backing array slot (mirrors
                // emit_arm64's IndexAddr pin with a temporary home meta).
                ic.write_int_dst(in.dst, 0, &type_i64(), addr);
                break;
            }
            case ThinOp::BoundsCheck: {
                // idx (src1) < len (src2 vreg or imm). Mirrors emit_arm64.
                int64_t idx = ic.read_int_vreg(in.src1);
                int64_t len = (in.src2 != 0) ? ic.read_int_vreg(in.src2) : in.imm.i;
                if (uint64_t(idx) >= uint64_t(len)) {
                    InterpTrap bt(TrapReason::BoundsCheck, "bounds check: index out of range");
                    if (in.args.size() == 3) {
                        bt.n_ops = 3;
                        bt.ops[0] = ic.read_int_vreg(in.args[0]);
                        bt.ops[1] = ic.read_int_vreg(in.args[1]);
                        bt.ops[2] = ic.read_int_vreg(in.args[2]);
                    } else if (!in.meta.range_check) {
                        bt.n_ops = 2; bt.ops[0] = idx; bt.ops[1] = len;   // GA-DIAG-04
                    }
                    throw bt;
                }
                break;
            }
            case ThinOp::DivOverflowCheck:
                // standalone guard — the interpreter's Div/Mod emit their own
                // inline guards, so this is a no-op (mirrors emit_arm64).
                break;
            case ThinOp::MakeSlice: {
                // materialize slice {ptr,len} from a backing array.
                int64_t ptr;
                if (in.meta.base_kind == AbsFixup::GlobalsBase) {
                    ptr = ic.ctx.globals_base + int64_t(int32_t(in.meta.addend));
                } else {
                    ptr = intptr_t(ic.frame.addr(in.meta.frame_off));
                }
                int64_t len = int64_t(in.meta.len);
                // The slice result stays in the vreg value table (NOT pinned to
                // frame_off — that would overwrite the backing array; mirrors
                // emit_arm64 MakeSlice). Both words are reset (no stale home
                // can survive on the len word).
                if (in.dst == 0) break;
                ic.write_slice_dst(in.dst, 0, in.meta.type, ptr, len);
                break;
            }
            case ThinOp::StructLitInit: {
                // store src1 (field value) at [frame + frame_off + field_off]
                int32_t addr_off = in.meta.frame_off + in.meta.field_off;
                const Type* ft = in.meta.type;
                if (ft && ft->is_float()) {
                    double d = ic.read_float_vreg(in.src1);
                    if (ft->prim == Prim::F32) ic.frame.store_f32(addr_off, float(d));
                    else                       ic.frame.store_f64(addr_off, d);
                } else if (ft && (ft->is_slice || ft->is_lambda)) {
                    int64_t ptr, len; ic.read_slice_vreg(in.src1, ptr, len);
                    ic.frame.store64(addr_off, ptr);
                    ic.frame.store64(addr_off + 8, len);
                } else {
                    int64_t val = normalize_int(ic.read_int_vreg(in.src1), ft);
                    int32_t w = value_bytes(ft, ic.structs());
                    ic.frame.store_int(addr_off, w < 8 ? w : 8, val);
                }
                break;
            }
            case ThinOp::ArrayLitInit: {
                // store src1 (element value) at [frame + frame_off + field_off]
                int32_t addr_off = in.meta.frame_off + in.meta.field_off;
                const Type* et = in.meta.type;
                if (et && et->is_float()) {
                    double d = ic.read_float_vreg(in.src1);
                    if (et->prim == Prim::F32) ic.frame.store_f32(addr_off, float(d));
                    else                       ic.frame.store_f64(addr_off, d);
                } else if (et && (et->is_slice || et->is_lambda)) {
                    int64_t ptr, len; ic.read_slice_vreg(in.src1, ptr, len);
                    ic.frame.store64(addr_off, ptr);
                    ic.frame.store64(addr_off + 8, len);
                } else {
                    int64_t val = normalize_int(ic.read_int_vreg(in.src1), et);
                    int32_t w = value_bytes(et, ic.structs());
                    ic.frame.store_int(addr_off, w < 8 ? w : 8, val);
                }
                break;
            }

            // ── guards (safety) ──
            case ThinOp::DepthCheck: {
                if (!ic.ectx || !ic.ctx.emit_depth_checks) break;
                int32_t depth = ic.ectx->call_depth;
                int32_t maxd = ic.ectx->max_call_depth;
                if (depth < 0 || int64_t(depth) >= int64_t(maxd) - 1) {   // (64 bit: maxd - 1 wraps at INT32_MIN)
                    EMBER_INTERP_TRAP_THROW(TrapReason::StackOverflow,
                        "stack overflow: call depth exceeded");
                }
                ic.ectx->call_depth = depth + 1;
                break;
            }
            case ThinOp::BudgetCheck: {
                if (!ic.ectx || !ic.ctx.emit_budget_checks) break;
                int64_t cost = in.imm.i;
                if (cost <= 0) break;
                if (ic.ectx->budget_remaining <= 0 ||
                    ic.ectx->budget_remaining <= cost) {
                    EMBER_INTERP_TRAP_THROW(TrapReason::BudgetExceeded,
                        "budget exceeded");
                }
                ic.ectx->budget_remaining -= cost;
                break;
            }
            case ThinOp::CallTargetGuard: {
                // The allowlist bit-test + range check. The handle is in src1.
                // Mirrors emit_arm64's emit_call_target_guard.
                if (ic.ctx.fn_slot_count <= 0 || ic.ctx.fn_allowlist_base == 0) break;
                int64_t handle = ic.read_int_vreg(in.src1);
                // cross-module handle (bit 63) skips the intra guard
                const bool cross_aware = (ic.ctx.module_handle_records_base != 0 ||
                                          (ic.handle_records && !ic.handle_records->empty()));
                if (cross_aware && ((uint64_t(handle) >> 63) & 1)) break;
                if (uint64_t(handle) >= uint64_t(ic.ctx.fn_slot_count)) {
                    EMBER_INTERP_TRAP_THROW(TrapReason::BadCallTarget,
                        "call-target provenance: handle out of range");
                }
                const uint8_t* allow = reinterpret_cast<const uint8_t*>(
                    intptr_t(ic.ctx.fn_allowlist_base));
                // bit test: (allow[handle/8] >> (handle%8)) & 1 — the bug that
                // was just fixed (isolate bit 0 so a higher set bit doesn't
                // authorize a clear slot).
                if (!((allow[handle / 8] >> (handle % 8)) & 1)) {
                    EMBER_INTERP_TRAP_THROW(TrapReason::BadCallTarget,
                        "call-target provenance: handle not a registered function");
                }
                break;
            }

            // ── try/catch/throw (pc-restore + call_depth-restore) ──
            case ThinOp::TryCatch: {
                if (!ic.ectx) {
                    EMBER_INTERP_TRAP_THROW(TrapReason::IllegalInstruction,
                        "try/catch requires a context");
                }
                // Unsigned compare: also rejects a negative (corrupted)
                // catch_depth, mirroring the tree codegen's guard.
                if (uint32_t(ic.ectx->catch_depth) >= uint32_t(context_t::MAX_CATCH_DEPTH)) {
                    EMBER_INTERP_TRAP_THROW(TrapReason::StackOverflow,
                        "try/catch nesting exceeded MAX_CATCH_DEPTH");
                }
                // Save the catch-entry block (meta.slot) + call_depth onto
                // BOTH the context's catch state (for cross-frame throws) AND
                // this invocation's catch stack. The invocation catch stack
                // is the primary mechanism; the context's catch_depth/
                // catch_saved_call_depths mirror the JIT for compatibility.
                CatchEntry ce;
                ce.block_idx = uint32_t(in.meta.slot);
                ce.saved_call_depth = ic.ectx->call_depth;
                ic.run.catches.push_back(ce);
                ic.ectx->catch_saved_call_depths[ic.ectx->catch_depth] = ic.ectx->call_depth;
                ic.ectx->catch_depth++;
                break;
            }
            case ThinOp::CatchCleanup: {
                if (!ic.ectx) break;
                int64_t pops = in.imm.i > 0 ? in.imm.i : 1;
                for (int64_t p = 0; p < pops; ++p) {
                    if (!ic.no_catch()) ic.run.catches.pop_back();
                    if (ic.ectx->catch_depth > 0) ic.ectx->catch_depth--;
                }
                break;
            }
            case ThinOp::CatchEntry: {
                // load thrown_value into the catch_name slot (meta.frame_off)
                // and, when requested (filtered catch / unwind pad), load
                // thrown_type_id into meta.field_off.
                if (!ic.ectx) break;
                int64_t tv = ic.ectx->thrown_value;
                if (in.meta.frame_off != 0) {
                    ic.frame.store64(in.meta.frame_off, tv);
                    // record the catch_name vreg (dst) at the slot
                    if (in.dst != 0) ic.set_homed(in.dst, in.meta.frame_off, &type_i64());
                }
                if (in.meta.field_off != 0) {
                    ic.frame.store64(in.meta.field_off, ic.ectx->thrown_type_id);
                }
                if (in.meta.data_temp_off != 0) {
                    ic.frame.check_slot(in.meta.data_temp_off, 8 + context_t::MAX_THROWN_PAYLOAD_BYTES);
                    int32_t pl = ic.ectx->thrown_payload_len;
                    if (uint32_t(pl) > uint32_t(context_t::MAX_THROWN_PAYLOAD_BYTES)) {
                        EMBER_INTERP_TRAP_THROW(TrapReason::IllegalInstruction,
                            "corrupt thrown payload length at catch entry");
                    }
                    ic.frame.store64(in.meta.data_temp_off, int64_t(pl));
                    if (pl > 0) {
                        std::memcpy(ic.frame.addr(in.meta.data_temp_off + 8),
                                    ic.ectx->thrown_payload, size_t(pl));
                    }
                }
                break;
            }
            case ThinOp::IntOverflowCheck: {
                const int64_t a = ic.read_int_vreg(in.src1);
                const int64_t b = (in.src2 == 0) ? in.imm.i : ic.read_int_vreg(in.src2);
                const int bits = (in.meta.width > 0 && in.meta.width <= 8) ? in.meta.width * 8 : 64;
                if (checked::signed_overflows(checked::Op(in.meta.cmp), a, b, bits)) {
                    InterpTrap ot(TrapReason::IntegerOverflow, "signed integer overflow");
                    ot.n_ops = (checked::Op(in.meta.cmp) == checked::Op::Neg) ? 1 : 2;
                    ot.ops[0] = checked::sext(a, bits);
                    ot.ops[1] = (ot.n_ops == 2) ? checked::sext(b, bits) : 0;
                    throw ot;
                }
                break;
            }
            case ThinOp::GcDerefCheck: {
                int64_t p = ic.read_int_vreg(in.src1);
                if (p == 0) {
                    EMBER_INTERP_TRAP_THROW(TrapReason::NullDeref, "null pointer dereference");
                }
                uint32_t del = 0;
                std::memcpy(&del, reinterpret_cast<const char*>(uintptr_t(p)) - 8, 4);
                if (del != 0) {
                    EMBER_INTERP_TRAP_THROW(TrapReason::NullDeref,
                        "use-after-free: access to deleted heap object");
                }
                break;
            }
            case ThinOp::Throw: {
                if (!ic.ectx) {
                    EMBER_INTERP_TRAP_THROW(TrapReason::IllegalInstruction,
                        "throw requires a context");
                }
                int64_t tv = ic.read_int_vreg(in.src1);
                int64_t tag = (in.src2 != 0) ? ic.read_int_vreg(in.src2) : 0;
                ic.ectx->thrown_value = tv;
                ic.ectx->thrown_type_id = tag;
                if (in.meta.frame_off != 0 && in.meta.len > 0) {
                    if (in.meta.len > context_t::MAX_THROWN_PAYLOAD_BYTES) {
                        EMBER_INTERP_TRAP_THROW(TrapReason::IllegalInstruction,
                            "throw payload exceeds MAX_THROWN_PAYLOAD_BYTES");
                    }
                    ic.frame.check_slot(in.meta.frame_off, in.meta.len);
                    ic.ectx->thrown_payload_len = in.meta.len;
                    std::memcpy(ic.ectx->thrown_payload,
                                ic.frame.addr(in.meta.frame_off), size_t(in.meta.len));
                } else if (in.meta.frame_off != 0 && in.meta.len == 0) {
                    ic.frame.check_slot(in.meta.frame_off, 8 + context_t::MAX_THROWN_PAYLOAD_BYTES);
                    int64_t pl = ic.frame.load64(in.meta.frame_off);
                    if (uint64_t(pl) > uint64_t(context_t::MAX_THROWN_PAYLOAD_BYTES)) {
                        EMBER_INTERP_TRAP_THROW(TrapReason::IllegalInstruction,
                            "corrupt saved thrown payload length at rethrow");
                    }
                    ic.ectx->thrown_payload_len = int32_t(pl);
                    if (pl > 0) {
                        std::memcpy(ic.ectx->thrown_payload,
                                    ic.frame.addr(in.meta.frame_off + 8), size_t(pl));
                    }
                } else {
                    ic.ectx->thrown_payload_len = 0;
                }
                if (ic.ectx->catch_depth == 0 || ic.no_catch()) {
                    // no handler: trap (unhandled throw -> host checkpoint)
                    EMBER_INTERP_TRAP_THROW(TrapReason::UnhandledThrow,
                        "unhandled throw (no enclosing try/catch)");
                }
                // catch_saved_call_depths has MAX_CATCH_DEPTH entries: never
                // index it with an out-of-range (host-corrupted) depth.
                if (uint32_t(ic.ectx->catch_depth) > uint32_t(context_t::MAX_CATCH_DEPTH)) {
                    EMBER_INTERP_TRAP_THROW(TrapReason::StackOverflow,
                        "throw: catch_depth out of range");
                }
                // has a handler: restore call_depth + jump to the catch entry.
                ic.ectx->catch_depth--;
                ic.ectx->call_depth = ic.ectx->catch_saved_call_depths[ic.ectx->catch_depth];
                CatchEntry ce = ic.run.catches.back();
                ic.run.catches.pop_back();
                catch_target = ce.block_idx;
                have_catch_target = true;
                break;
            }

            default:
                EMBER_INTERP_TRAP_THROW(TrapReason::IllegalInstruction,
                    "interpret_thin: unhandled ThinOp");
                break;
            }
}

static bool exec_fallback_term(InterpCtx& ic, const ThinTerm& term,
                               uint32_t cur_block, uint32_t& next_block,
                               InterpResult& result) {
    const ThinFunction& thf = ic.thf;
    switch (term.kind) {
    case TermKind::None:
        next_block = uint32_t(cur_block + 1);
        if (next_block >= thf.blocks.size()) {
            result.kind = InterpResult::K::Void;
            return true;
        }
        return false;
    case TermKind::Jmp:
        next_block = term.target;
        return false;
    case TermKind::Branch: {
        bool cond = ic.read_int_vreg(term.cond) != 0;
        next_block = cond ? term.target : term.false_target;
        return false;
    }
    case TermKind::Return:
        if (thf.frame.returns_struct_by_ptr) {
            result.kind = InterpResult::K::Int;
            result.i = intptr_t(ic.struct_ret_dest);
            return true;
        }
        if (term.ret == 0 || thf.ret_type == nullptr || thf.ret_type->is_void()) {
            result.kind = InterpResult::K::Void;
            return true;
        }
        if (thf.ret_type->is_float()) {
            result.kind = InterpResult::K::Float;
            result.f = ic.read_float_vreg(term.ret);
            return true;
        }
        if (thf.ret_type->is_slice || thf.ret_type->is_lambda) {
            int64_t ptr, len; ic.read_slice_vreg(term.ret, ptr, len);
            result.kind = InterpResult::K::Slice;
            result.slice_ptr = ptr;
            result.slice_len = len;
            return true;
        }
        result.kind = InterpResult::K::Int;
        result.i = normalize_int(ic.read_int_vreg(term.ret), thf.ret_type);
        return true;
    case TermKind::Trap:
        if (term.loc.line != 0 || term.trap_text) {
            InterpTrap tt(TrapReason(term.trap_reason),
                          term.trap_text ? trap_text_of(term.trap_text).c_str()
                          : term.trap_reason == uint8_t(TrapReason::MissingReturn)
                              ? trap_term_detail(term.trap_reason, thf.name).c_str()
                              : "trap terminator");
            tt.loc = term.loc; tt.fn = &thf;
            throw tt;
        }
        EMBER_INTERP_TRAP_THROW(TrapReason(term.trap_reason),
                                term.trap_reason == uint8_t(TrapReason::MissingReturn)
                                    ? trap_term_detail(term.trap_reason, thf.name).c_str()
                                    : "trap terminator");
    }
    return false;
}

static inline bool eval_flt_cmp(double a, double b, uint8_t pred) {
    if (std::isnan(a) || std::isnan(b)) return pred == 1;
    switch (pred) {
    case 0: return a == b;
    case 1: return a != b;
    case 2: return a <  b;
    case 3: return a <= b;
    case 4: return a >  b;
    case 5: return a >= b;
    default: return false;
    }
}

static inline int64_t exec_int_divmod(int64_t a, int64_t b, uint8_t flags,
                                      uint16_t bits, bool is_mod) {
    // nearly every division of a game: both fit 32 bits, and there the machine divides faster (a narrow signed type is left to the code below: its
    // operands have to be narrowed first)
    if (b > 0 && a == int32_t(a) && b == int32_t(b) && (flags == 0 || (a >= 0 && (flags & 0x80u))))
        return is_mod ? int64_t(int32_t(a) % int32_t(b)) : int64_t(int32_t(a) / int32_t(b));
    const bool is_unsigned = (flags & 0x80u) != 0;
    const uint8_t nk = uint8_t(flags & 0x7Fu);
    if (!is_unsigned) {
        a = interp_bc::apply_norm(a, nk);
        b = interp_bc::apply_norm(b, nk);
    }
    if (__builtin_expect(b == 0, 0)) {
        InterpTrap dt(TrapReason::DivByZero, "integer division by zero");
        dt.n_ops = 2; dt.ops[0] = a; dt.ops[1] = b;
        dt.ops_unsigned = is_unsigned;
        throw dt;
    }
    if (!is_unsigned && __builtin_expect(b == -1, 0)) {
        const int64_t minw = bits >= 64 ? INT64_MIN : -(int64_t(1) << (bits - 1));
        if (a == minw) {
            InterpTrap dt(TrapReason::DivOverflow, "signed division overflow");
            dt.n_ops = 2; dt.ops[0] = a; dt.ops[1] = b;
            throw dt;
        }
    }
    if (!is_mod)
        return is_unsigned ? int64_t(uint64_t(a) / uint64_t(b)) : (a / b);
    return is_unsigned ? int64_t(uint64_t(a) % uint64_t(b)) : (a % b);
}

// ─── the loop ───
#ifndef EMBER_BC_COMPUTED_GOTO
#if defined(__GNUC__) && !defined(__EMSCRIPTEN__) && !defined(_MSC_VER)
#define EMBER_BC_COMPUTED_GOTO 1
#else
#define EMBER_BC_COMPUTED_GOTO 0
#endif
#endif

static inline int64_t load_part(const uint8_t* p, uint16_t w, uint8_t nk) {
    uint64_t u;
    switch (w) {
    case 1: u = p[0]; break;
    case 2: { uint16_t x; std::memcpy(&x, p, 2); u = x; break; }
    case 4: { uint32_t x; std::memcpy(&x, p, 4); u = x; break; }
    default: u = uint64_t(load_any(p)); break;
    }
    return interp_bc::apply_norm(int64_t(u), nk);
}
static inline void store_part(uint8_t* p, uint16_t w, int64_t v) {
    switch (w) {
    case 1: p[0] = uint8_t(v); return;
    case 2: { const uint16_t x = uint16_t(v); std::memcpy(p, &x, 2); return; }
    case 4: { const uint32_t x = uint32_t(v); std::memcpy(p, &x, 4); return; }
    default: store_any(p, v); return;
    }
}
static inline double load_f32(const uint8_t* p) { float f; std::memcpy(&f, p, 4); return double(f); }
static inline void store_f32(uint8_t* p, double d) { const float f = float(d); std::memcpy(p, &f, 4); }

[[noreturn]] static void trap_bounds(int64_t idx, int64_t len, bool range) {
    InterpTrap bt(TrapReason::BoundsCheck, "bounds check: index out of range");
    if (!range) { bt.n_ops = 2; bt.ops[0] = idx; bt.ops[1] = len; }   // GA-DIAG-04
    throw bt;
}
[[noreturn]] static void trap_budget() { EMBER_INTERP_TRAP_THROW(TrapReason::BudgetExceeded, "budget exceeded"); }
[[noreturn]] static void trap_term(const ThinFunction& thf, const ThinTerm& term) {
    if (term.loc.line != 0 || term.trap_text) {
        InterpTrap tt(TrapReason(term.trap_reason),
                      term.trap_text ? trap_text_of(term.trap_text).c_str()
                      : term.trap_reason == uint8_t(TrapReason::MissingReturn)
                          ? trap_term_detail(term.trap_reason, thf.name).c_str()
                          : "trap terminator");
        tt.loc = term.loc; tt.fn = &thf;
        throw tt;
    }
    EMBER_INTERP_TRAP_THROW(TrapReason(term.trap_reason),
                            term.trap_reason == uint8_t(TrapReason::MissingReturn)
                                ? trap_term_detail(term.trap_reason, thf.name).c_str()
                                : "trap terminator");
}
static inline void depth_check(context_t* ectx, bool on) {
    if (!on) return;
    const int32_t depth = ectx->call_depth;
    if (__builtin_expect(depth < 0 || int64_t(depth) >= int64_t(ectx->max_call_depth) - 1, 0))   // (64 bit: maxd - 1 wraps at INT32_MIN)
        EMBER_INTERP_TRAP_THROW(TrapReason::StackOverflow, "stack overflow: call depth exceeded");
    ectx->call_depth = depth + 1;
}

static void interpret_thin_impl(InterpCtx& ic) {
    const ThinFunction& thf = ic.thf;
    const interp_bc::BcFunction& bc = *ic.bc;

    ic.gc_link_frame();

    // Fail-safe coarse entry budget charge (mirrors emit_arm64's prologue check).
    context_t* const ectx = ic.ectx;
    const bool check_budget = ectx && ic.ctx.emit_budget_checks;
    const bool check_depth = ectx && ic.ctx.emit_depth_checks;
    if (check_budget && !ic.entry_has_budget_check) {
        const int64_t cost = ic.entry_cost;
        if (cost > 0 && ectx->budget_remaining <= cost) {   // (reported at the call: this function is not `top` yet)
            EMBER_INTERP_TRAP_THROW(TrapReason::BudgetExceeded,
                "budget exceeded at function entry");
        }
        ectx->budget_remaining -= cost;
    }

    ic.run.top = &ic;

    using namespace interp_bc;
    const BcInstr* const code = bc.code.data();
    const BcInstr* pc = code;   // behind the running instruction until it is done
    #define HERE() (ic.pc = pc)  // before anything that can trap or call: a trap belongs to the instruction before it (place_trap)
    #define ins (pc[-1])        // (read field by field where a handler wants it: the jump to the next handler stays so short that the compiler
                                // puts a copy of it behind every handler, which is what lets the processor foresee it)
    uint8_t* const fp = reinterpret_cast<uint8_t*>(ic.vraw);
    uint8_t* const g = reinterpret_cast<uint8_t*>(intptr_t(ic.ctx.globals_base));

    InterpResult& result = ic.result;
#if EMBER_INTERP_STATS
    interp_stats::Trail trail(thf.blocks.size(), bc.n_regs, size_t(bc.zero_bytes));
    #define BC_COUNT() trail.see(ins, thf)
#else
    #define BC_COUNT() do {} while (0)
#endif

#if EMBER_BC_COMPUTED_GOTO
    static const void* const dispatch_tbl[OP_COUNT] = {
#define EMBER_BC_LABEL(n, a, b, c, p) &&L_OP_##n,
        EMBER_BC_OPS(EMBER_BC_LABEL)
#undef EMBER_BC_LABEL
    };
    #define BC_CASE(name) L_##name:
    #define BC_NEXT() do { ++pc; BC_COUNT(); goto *dispatch_tbl[ins.op]; } while (0)
#else
    #define BC_CASE(name) case name:
    #define BC_NEXT() break
#endif
    // the operands: whole numbers, floats
    #define A_I(v) store8(fp + ins.a, (v))
    #define A_F(v) store8f(fp + ins.a, (v))
    #define B_I load8(fp + ins.b)
    #define C_I load8(fp + ins.c)
    #define B_F load8f(fp + ins.b)
    #define C_F load8f(fp + ins.c)
    #define B_U uint64_t(load8(fp + ins.b))
    #define C_U uint64_t(load8(fp + ins.c))
    #define BRANCH(cond) { if (cond) pc = code + ins.a; BC_NEXT(); }
    #define FLOAT_OP(expr) { \
        double x = B_F, y = C_F; \
        if (ins.flags) { x = double(float(x)); y = double(float(y)); } \
        double r = (expr); \
        if (ins.flags) r = double(float(r)); \
        A_F(r); BC_NEXT(); }

#if EMBER_BC_COMPUTED_GOTO
    BC_NEXT();
#else
    for (;;) {
        ++pc;
        BC_COUNT();
        switch (ins.op) {
#endif

    BC_CASE(OP_FALLBACK) {
        HERE();
        uint32_t catch_target = 0;
        bool have_catch_target = false;
        exec_fallback_instr(ic, thf.blocks[size_t(ins.a)].instrs[size_t(ins.b)], catch_target, have_catch_target);
        if (__builtin_expect(have_catch_target, 0)) {
            if (catch_target >= bc.block_pc.size() || bc.block_pc[catch_target] == kNoPc)
                EMBER_INTERP_TRAP_THROW(TrapReason::IllegalInstruction,
                    "interpret_thin: catch target out of range");
            pc = code + bc.block_pc[catch_target];
        }
        BC_NEXT();
    }
    BC_CASE(OP_TERM_FALLBACK) {
        HERE();
        uint32_t next_blk = 0;
        if (exec_fallback_term(ic, thf.blocks[size_t(ins.a)].term, uint32_t(ins.a), next_blk, result))
            return;
        if (next_blk >= bc.block_pc.size() || bc.block_pc[next_blk] == kNoPc)
            EMBER_INTERP_TRAP_THROW(TrapReason::IllegalInstruction, "interpret_thin: jump target out of range");
        pc = code + bc.block_pc[next_blk];
        BC_NEXT();
    }

    // ── moves ──
    BC_CASE(OP_MOV)   { A_I(B_I); BC_NEXT(); }
    BC_CASE(OP_NORM)  { A_I(apply_norm(B_I, ins.flags)); BC_NEXT(); }
    BC_CASE(OP_F2F32) { A_F(double(float(B_F))); BC_NEXT(); }
    BC_CASE(OP_LDFW)  { A_I(load_part(fp + ins.b, 8, ins.flags)); BC_NEXT(); }
    BC_CASE(OP_LDF32) { A_F(load_f32(fp + ins.b)); BC_NEXT(); }
    BC_CASE(OP_STFW)  { store_part(fp + ins.a, ins.aux, B_I); BC_NEXT(); }
    BC_CASE(OP_STF32) { store_f32(fp + ins.a, B_F); BC_NEXT(); }

    // ── globals ──
    BC_CASE(OP_LDG)    { A_I(load_any(g + ins.c)); BC_NEXT(); }
    BC_CASE(OP_LDGW)   { A_I(load_part(g + ins.c, ins.aux, ins.flags)); BC_NEXT(); }
    BC_CASE(OP_LDGF32) { A_F(load_f32(g + ins.c)); BC_NEXT(); }
    BC_CASE(OP_LDGP)   { A_I(int64_t(uint64_t(load_any(g + ins.c)) + uint64_t(ic.ctx.globals_base))); BC_NEXT(); }   // relative -> absolute
    BC_CASE(OP_STG)    { store_any(g + ins.c, B_I); BC_NEXT(); }
    BC_CASE(OP_STGW)   { store_part(g + ins.c, ins.aux, B_I); BC_NEXT(); }
    BC_CASE(OP_STGF32) { store_f32(g + ins.c, B_F); BC_NEXT(); }
    BC_CASE(OP_STGP)   { store_any(g + ins.c, int64_t(B_U - uint64_t(ic.ctx.globals_base))); BC_NEXT(); }             // absolute -> relative

    // ── memory behind an address ──
    #define ADDR(l) (reinterpret_cast<uint8_t*>(intptr_t(load8(fp + (l)))) + ins.c)
    BC_CASE(OP_LDA)    { A_I(load_any(ADDR(ins.b))); BC_NEXT(); }
    BC_CASE(OP_LDAW)   { A_I(load_part(ADDR(ins.b), ins.aux, ins.flags)); BC_NEXT(); }
    BC_CASE(OP_LDAF32) { A_F(load_f32(ADDR(ins.b))); BC_NEXT(); }
    BC_CASE(OP_STA)    { store_any(ADDR(ins.a), B_I); BC_NEXT(); }
    BC_CASE(OP_STAW)   { store_part(ADDR(ins.a), ins.aux, B_I); BC_NEXT(); }
    BC_CASE(OP_STAF32) { store_f32(ADDR(ins.a), B_F); BC_NEXT(); }
    #undef ADDR

    BC_CASE(OP_LIT) {
        HERE();
        int64_t len = 0;
        const uint8_t* text = make_literal(ic, thf.blocks[size_t(ins.b)].instrs[size_t(ins.c)], len);
        A_I(intptr_t(text));
        store8(fp + ins.a + 8, len);
        BC_NEXT();
    }

    // ── addresses ──
    #define SUM(base, dist, ix) int64_t(uint64_t(base) + uint64_t(int64_t(dist)) + uint64_t(ix) * uint64_t(ins.aux))
    BC_CASE(OP_ADDRG) { A_I(SUM(ic.ctx.globals_base, ins.c, 0)); BC_NEXT(); }
    BC_CASE(OP_ADDRF) { A_I(SUM(intptr_t(fp), ins.c, 0)); BC_NEXT(); }
    BC_CASE(OP_IDXG)  { A_I(SUM(ic.ctx.globals_base, ins.c, B_I)); BC_NEXT(); }
    BC_CASE(OP_IDXF)  { A_I(SUM(intptr_t(fp), ins.c, B_I)); BC_NEXT(); }
    BC_CASE(OP_IDXR)  { A_I(SUM(B_I, 0, C_I)); BC_NEXT(); }

    // ── whole numbers ──
    // Two's-complement wrap (mirrors the JIT's add/sub/mul); computed unsigned so i64 overflow is not C++ UB.
    BC_CASE(OP_ADD) { A_I(int64_t(B_U + C_U)); BC_NEXT(); }
    BC_CASE(OP_MADD) { A_I(int64_t(B_U * C_U + uint64_t(load8(fp + pc->a)))); ++pc; BC_NEXT(); }
    BC_CASE(OP_SUB) { A_I(int64_t(B_U - C_U)); BC_NEXT(); }
    BC_CASE(OP_MUL) { A_I(int64_t(B_U * C_U)); BC_NEXT(); }
    BC_CASE(OP_AND) { A_I(B_I & C_I); BC_NEXT(); }
    BC_CASE(OP_OR)  { A_I(B_I | C_I); BC_NEXT(); }
    BC_CASE(OP_XOR) { A_I(B_I ^ C_I); BC_NEXT(); }
    BC_CASE(OP_SHL) { A_I(int64_t(B_U << (C_I & 63))); BC_NEXT(); }
    BC_CASE(OP_SHR) { A_I(int64_t(B_U >> (C_I & 63))); BC_NEXT(); }
    BC_CASE(OP_SAR) { A_I(B_I >> (C_I & 63)); BC_NEXT(); }
    BC_CASE(OP_DIV) { HERE(); A_I(apply_norm(exec_int_divmod(B_I, C_I, ins.flags, ins.aux, false), uint8_t(ins.flags & 0x7Fu))); BC_NEXT(); }
    BC_CASE(OP_MOD) { HERE(); A_I(apply_norm(exec_int_divmod(B_I, C_I, ins.flags, ins.aux, true), uint8_t(ins.flags & 0x7Fu))); BC_NEXT(); }
    BC_CASE(OP_NEG)    { A_I(int64_t(uint64_t(0) - B_U)); BC_NEXT(); }
    BC_CASE(OP_NOT)    { A_I(B_I == 0 ? 1 : 0); BC_NEXT(); }
    BC_CASE(OP_BITNOT) { A_I(~B_I); BC_NEXT(); }
    BC_CASE(OP_EQ)   { A_I(B_I == C_I ? 1 : 0); BC_NEXT(); }
    BC_CASE(OP_NE)   { A_I(B_I != C_I ? 1 : 0); BC_NEXT(); }
    BC_CASE(OP_LT)   { A_I(B_I < C_I ? 1 : 0); BC_NEXT(); }
    BC_CASE(OP_LE)   { A_I(B_I <= C_I ? 1 : 0); BC_NEXT(); }
    BC_CASE(OP_LTU)  { A_I(B_U < C_U ? 1 : 0); BC_NEXT(); }
    BC_CASE(OP_LEU)  { A_I(B_U <= C_U ? 1 : 0); BC_NEXT(); }
    BC_CASE(OP_LAND) { A_I((B_I != 0) & (C_I != 0) ? 1 : 0); BC_NEXT(); }
    BC_CASE(OP_LOR)  { A_I((B_I | C_I) != 0 ? 1 : 0); BC_NEXT(); }

    // ── floats ──
    BC_CASE(OP_FADD) FLOAT_OP(x + y)
    BC_CASE(OP_FSUB) FLOAT_OP(x - y)
    BC_CASE(OP_FMUL) FLOAT_OP(x * y)
    BC_CASE(OP_FDIV) FLOAT_OP(x / y)
    BC_CASE(OP_FMOD) FLOAT_OP(std::fmod(x, y))
    BC_CASE(OP_FCMP) { A_I(eval_flt_cmp(B_F, C_F, ins.flags) ? 1 : 0); BC_NEXT(); }
    BC_CASE(OP_I2F) {   // ONE rounding to nearest even (see the Cast handler)
        const int64_t v = B_I;
        double d;
        switch (ins.flags) {
        case 0:  d = numconv::i64_to_f64(v); break;
        case 1:  d = numconv::u64_to_f64(uint64_t(v)); break;
        case 2:  d = double(numconv::i64_to_f32(v)); break;
        default: d = double(numconv::u64_to_f32(uint64_t(v))); break;
        }
        A_F(d);
        BC_NEXT();
    }
    BC_CASE(OP_F2I) { A_I(numconv::f64_to_int_sat(B_F, ins.aux, (ins.flags & 1) != 0)); BC_NEXT(); }

    // ── guards ──
    BC_CASE(OP_BUDGET) {
        if (check_budget) {
            const int64_t rem = ectx->budget_remaining;
            if (__builtin_expect(rem <= ins.b, 0)) { HERE(); trap_budget(); }
            ectx->budget_remaining = rem - ins.b;
        }
        BC_NEXT();
    }
    BC_CASE(OP_DEPTH) { HERE(); depth_check(ectx, check_depth); BC_NEXT(); }
    BC_CASE(OP_BCK) {
        const int64_t idx = B_I, len = C_I;
        if (__builtin_expect(uint64_t(idx) >= uint64_t(len), 0)) { HERE(); trap_bounds(idx, len, ins.flags != 0); }
        BC_NEXT();
    }

    // ── calls ──
    BC_CASE(OP_CALLN) {
        HERE();
        if (ins.flags & 1) depth_check(ectx, check_depth);
        call_native_site(ic, fp, g, ins.a, ins.b);
        BC_NEXT();
    }
    BC_CASE(OP_CALLS) {
        HERE();
        if (ins.flags & 1) depth_check(ectx, check_depth);
        uint32_t catch_target = 0;
        if (__builtin_expect(!call_script_site(ic, fp, g, ins.a, ins.b, catch_target), 0)) {
            if (catch_target >= bc.block_pc.size() || bc.block_pc[catch_target] == kNoPc)
                EMBER_INTERP_TRAP_THROW(TrapReason::IllegalInstruction,
                    "interpret_thin: catch target out of range");
            pc = code + bc.block_pc[catch_target];
        }
        BC_NEXT();
    }

    // ── elements: the check, the address and the load in one; pc->a = the length, pc->b = the distance ──
    #define CHECKED_INDEX() \
        const int64_t idx = B_I, len = load8(fp + pc->a); \
        if (__builtin_expect(uint64_t(idx) >= uint64_t(len), 0)) { HERE(); trap_bounds(idx, len, false); }
    BC_CASE(OP_ELG) {
        CHECKED_INDEX();
        A_I(load_any(reinterpret_cast<const uint8_t*>(intptr_t(SUM(ic.ctx.globals_base, ins.c, idx)))));
        ++pc;
        BC_NEXT();
    }
    #define PART_AT(address) load_part(reinterpret_cast<const uint8_t*>(intptr_t(address)), uint16_t(1u << (ins.flags >> 4)), ins.flags & 7)
    BC_CASE(OP_ELGW) { CHECKED_INDEX(); A_I(PART_AT(SUM(ic.ctx.globals_base, ins.c, idx))); ++pc; BC_NEXT(); }
    BC_CASE(OP_ELRW) { CHECKED_INDEX(); A_I(PART_AT(SUM(C_I, pc->b, idx))); ++pc; BC_NEXT(); }
    #undef PART_AT
    BC_CASE(OP_ELGA) { CHECKED_INDEX(); A_I(SUM(ic.ctx.globals_base, ins.c, idx)); ++pc; BC_NEXT(); }
    BC_CASE(OP_ELR) {
        CHECKED_INDEX();
        A_I(load_any(reinterpret_cast<const uint8_t*>(intptr_t(SUM(C_I, pc->b, idx)))));
        ++pc;
        BC_NEXT();
    }
    BC_CASE(OP_ELRA) { CHECKED_INDEX(); A_I(SUM(C_I, 0, idx)); ++pc; BC_NEXT(); }
    #undef CHECKED_INDEX
    #undef SUM

    // ── jumps ──
    BC_CASE(OP_JMP) { pc = code + ins.a; BC_NEXT(); }
    BC_CASE(OP_BUDGET_JMP) {
        if (check_budget) {
            const int64_t rem = ectx->budget_remaining;
            if (__builtin_expect(rem <= ins.b, 0)) { HERE(); trap_budget(); }
            ectx->budget_remaining = rem - ins.b;
        }
        pc = code + ins.a;
        BC_NEXT();
    }
    BC_CASE(OP_BEQ)  BRANCH(B_I == C_I)
    BC_CASE(OP_BNE)  BRANCH(B_I != C_I)
    BC_CASE(OP_BLT)  BRANCH(B_I < C_I)
    BC_CASE(OP_BLE)  BRANCH(B_I <= C_I)
    BC_CASE(OP_BLTU) BRANCH(B_U < C_U)
    BC_CASE(OP_BLEU) BRANCH(B_U <= C_U)
    #define G_I load_any(g + ins.c)
    BC_CASE(OP_BEQG) BRANCH(B_I == G_I)
    BC_CASE(OP_BNEG) BRANCH(B_I != G_I)
    BC_CASE(OP_BLTG) BRANCH(B_I < G_I)
    BC_CASE(OP_BLEG) BRANCH(B_I <= G_I)
    BC_CASE(OP_BGTG) BRANCH(B_I > G_I)
    BC_CASE(OP_BGEG) BRANCH(B_I >= G_I)
    // the end of a loop: the step, the budget check, the compare with the limit
    #define LOOP_END(cond) { \
        const int64_t v = int64_t(B_U + uint64_t(load8(fp + pc->a))); \
        store8(fp + ins.b, v); \
        if (check_budget) { \
            const int64_t rem = ectx->budget_remaining; \
            if (__builtin_expect(rem <= pc->b, 0)) { HERE(); trap_budget(); } \
            ectx->budget_remaining = rem - pc->b; \
        } \
        pc = (cond) ? code + ins.a : pc + 1; \
        BC_NEXT(); }
    BC_CASE(OP_FORLT)  LOOP_END(v < C_I)
    BC_CASE(OP_FORLE)  LOOP_END(v <= C_I)
    BC_CASE(OP_FORLTG) LOOP_END(v < G_I)
    #undef LOOP_END
    #undef G_I
    BC_CASE(OP_BFC)  BRANCH(eval_flt_cmp(B_F, C_F, ins.flags & 7) != ((ins.flags & 8) != 0))
    BC_CASE(OP_RET_VOID) {
        result.kind = InterpResult::K::Void;
        return;
    }
    BC_CASE(OP_RET_INT) {
        result.kind = InterpResult::K::Int;
        result.i = apply_norm(B_I, ins.flags);
        return;
    }
    BC_CASE(OP_RET_FLT) {
        result.kind = InterpResult::K::Float;
        result.f = B_F;
        return;
    }
    BC_CASE(OP_TERM_TRAP) { HERE(); trap_term(thf, thf.blocks[size_t(ins.a)].term); }

#if EMBER_BC_COMPUTED_GOTO
    BC_CASE(OP_EXT) { HERE(); EMBER_INTERP_TRAP_THROW(TrapReason::IllegalInstruction, "interpret_thin: invalid bytecode opcode"); }
#else
        default:
            HERE();
            EMBER_INTERP_TRAP_THROW(TrapReason::IllegalInstruction,
                "interpret_thin: invalid bytecode opcode");
        }
    }
#endif
    #undef ins
    #undef HERE
    #undef BC_CASE
    #undef BC_NEXT
    #undef BC_COUNT
    #undef A_I
    #undef A_F
    #undef B_I
    #undef C_I
    #undef B_F
    #undef C_F
    #undef B_U
    #undef C_U
    #undef BRANCH
    #undef FLOAT_OP
}

// Where a trap happened: the running instruction's source operation, and with debug_trap_locs the calls that led to it.
static void place_trap(const InterpRun& run, InterpTrap& t) {
    using namespace interp_bc;
    for (const InterpCtx* c = run.top; c; c = c->caller) {
        if (!c->pc) continue;
        const BcSrc& s = c->bc->src_map[size_t(c->pc - c->bc->code.data()) - 1];
        if (s.instr == kSrcTerm) continue;
        const ThinInstr& orig = c->thf.blocks[s.block].instrs[s.instr];
        if (t.loc.line == 0) {
            t.loc = orig.loc;
            if (t.loc.line != 0) t.fn = &c->thf;
        } else if (t.fn && c->ctx.debug_trap_locs) {
            if (t.callers.size() < kMaxTrapCallers) t.callers.emplace_back(orig.loc, &c->thf);
            else t.callers_truncated = true;
        }
    }
}

} // anon namespace

// ─── the public entry points ───
void interp_set_audit_for_test(bool on) { g_interp_audit = on; }
#if defined(__EMSCRIPTEN__)
void interp_set_fault_for_test(int) {}
#else
void interp_set_fault_for_test(int fault) { interp_bc::g_bc_fault = fault; }
#endif
InterpEpoch::InterpEpoch() : no(next_run()) {}
InterpHold::InterpHold(const InterpEpoch& e) : before_(t_held_run) { t_held_run = e.no; }
InterpHold::~InterpHold() { t_held_run = before_; }

namespace {
// Record a trap on the context (the top-level entry points' trap report).
void record_interp_trap(context_t* ectx, const CodeGenCtx& ctx, const InterpTrap& t) {
    if (ectx) {
        ectx->last_trap = t.reason;
        ectx->last_error = t.detail;
        if (ctx.debug_trap_locs) {
            // GA-DIAG-04: the same report the JIT capture builds.
            TrapLocation L;
            if (t.fn) {
                const SourceMap* sm = ctx.debug_source_map.get();
                L.known = true;
                L.site = make_trap_frame(sm, t.fn->report_name(), t.loc.line, t.loc.col);
                for (const auto& c : t.callers)
                    L.callers.push_back(make_trap_frame(sm, c.second->report_name(), c.first.line, c.first.col));
                L.callers_truncated = t.callers_truncated;
                L.operand_count = t.n_ops;
                L.operands_unsigned = t.ops_unsigned;
                L.operands[0] = t.ops[0]; L.operands[1] = t.ops[1]; L.operands[2] = t.ops[2];
                L.thrown_value = ectx->thrown_value;
            }
            ectx->last_trap_loc = std::move(L);
        }
    }
}
// A non-trap C++ exception (std::bad_alloc from a huge frame or a native's
// allocation, std::length_error, ...) must not unwind into the embedding
// host: report it as a resource-exhaustion trap instead.
InterpTrap host_exception_trap(const std::exception& e) {
    return InterpTrap(TrapReason::BudgetExceeded,
                      std::string("interpret_thin: host exception: ") + e.what());
}
} // namespace

namespace {
// One top-level interpretation (shared by the four public entry points).
// Everything that can trap — the struct-return / argument checks in
// place_params and the frame allocation in the InterpCtx constructor
// included — runs inside the try, so no InterpTrap or host exception ever
// unwinds into the embedder. On a trap the context's call_depth and
// catch_depth are restored to their entry values: the C++ unwind skips every
// interpreted frame's depth-leave / CatchCleanup, so without the restore a
// reused context would stay poisoned (a later call two levels deep trapping
// StackOverflow, or every `try` tripping MAX_CATCH_DEPTH). Restoring (rather
// than zeroing) keeps a native->script re-entry correct. last_trap /
// last_error are recorded first and survive.
bool run_top_level(const ThinFunction& thf, const InterpDispatch& dispatch,
                   const CodeGenCtx& ctx, context_t* ectx,
                   const int64_t* args, size_t nargs, void* struct_ret_dest,
                   const InterpCrossModuleTables* cross_module_tables,
                   const InterpHandleRecords* handle_records,
                   InterpResult& out, TrapReason& reason) {
    const int32_t saved_call_depth = ectx ? ectx->call_depth : 0;
    const int32_t saved_catch_depth = ectx ? ectx->catch_depth : 0;
    // String-literal copies live as long as the OUTERMOST interpretation on
    // this thread: a native->script re-entry reuses the running arena, so a
    // literal slice it lets escape does not dangle when it returns. Declared
    // before the try so it outlives every InterpCtx (whose destructors touch
    // it) and is released on every exit path.
    LiteralArena own_arena;
    struct LiteralScope {
        bool owner;
        explicit LiteralScope(LiteralArena* a) : owner(t_lit_arena == nullptr) {
            if (owner) { t_lit_arena = a; a->run = next_run(); }
        }
        ~LiteralScope() { if (owner) t_lit_arena = nullptr; }
    } literal_scope(&own_arena);
    // What the invocations change and a trap leaves as it is at that moment.
    InterpRun run{t_held_run != 0 ? t_held_run : t_lit_arena->run, t_interp_arena, t_lit_arena, nullptr, {}};
    const InterpArena::Mark saved_mark = run.arena.mark();
    const uint32_t saved_lit_depth = run.lits->depth;
    gc::GcFrameRecord* const saved_gc_head = ectx ? ectx->gc_frame_head : nullptr;
    // GA-SAFE-03: extension stores called from this interpretation charge ectx's
    // quota (no ectx: keep whatever the host already declared).
    StoreContextScope store_scope(ectx ? ectx : tls_store_context);
    try {
        InterpCtx& ic = InterpCtx::enter(thf, dispatch, ctx, ectx, cross_module_tables, handle_records,
                                         struct_ret_dest, run, interp_side_of(thf, ctx.use_gc_env, run.no));
        place_params(ic, args, nargs);
        interpret_thin_impl(ic);
        out = ic.result;
        ic.leave();
        t_interp_trap_loc = Loc{0, 0};
        t_interp_trap_nops = 0;
        return true;
    } catch (InterpTrap& t) {
        place_trap(run, t);
        record_interp_trap(ectx, ctx, t);
        t_interp_trap_loc = t.loc;
        t_interp_trap_nops = t.n_ops;
        t_interp_trap_ops[0] = t.ops[0]; t_interp_trap_ops[1] = t.ops[1];
        reason = t.reason;
    } catch (const std::exception& e) {
        t_interp_trap_loc = Loc{0, 0};
        t_interp_trap_nops = 0;
        InterpTrap t = host_exception_trap(e);
        record_interp_trap(ectx, ctx, t);
        reason = t.reason;
    }
    run.arena.rewind(saved_mark);
    run.lits->depth = saved_lit_depth;
    if (ectx) {
        ectx->gc_frame_head = saved_gc_head;
        ectx->call_depth = saved_call_depth;
        ectx->catch_depth = saved_catch_depth;
    }
    return false;
}
} // namespace

int64_t interpret_thin_i64(const ThinFunction& thf,
                           const InterpDispatch& dispatch,
                           const CodeGenCtx& ctx,
                           context_t* ectx,
                           const int64_t* args, size_t nargs,
                           void* struct_ret_dest,
                           const InterpCrossModuleTables* cross_module_tables,
                           const InterpHandleRecords* handle_records) {
    InterpResult r; TrapReason reason = TrapReason::None;
    if (!run_top_level(thf, dispatch, ctx, ectx, args, nargs, struct_ret_dest,
                       cross_module_tables, handle_records, r, reason))
        return 0;
    if (r.kind == InterpResult::K::Float) return int64_t(r.f);  // shouldn't happen for i64 ret
    if (r.kind == InterpResult::K::Slice) return r.slice_ptr;   // slice ptr (test reads via _slice_result)
    return r.i;
}

double interpret_thin_f64(const ThinFunction& thf,
                          const InterpDispatch& dispatch,
                          const CodeGenCtx& ctx,
                          context_t* ectx,
                          const int64_t* args, size_t nargs,
                          void* struct_ret_dest,
                          const InterpCrossModuleTables* cross_module_tables,
                          const InterpHandleRecords* handle_records) {
    InterpResult r; TrapReason reason = TrapReason::None;
    if (!run_top_level(thf, dispatch, ctx, ectx, args, nargs, struct_ret_dest,
                       cross_module_tables, handle_records, r, reason))
        return 0.0;
    if (r.kind == InterpResult::K::Float) return r.f;
    return double(r.i);  // int return read as double (shouldn't happen)
}

void interpret_thin_void(const ThinFunction& thf,
                         const InterpDispatch& dispatch,
                         const CodeGenCtx& ctx,
                         context_t* ectx,
                         const int64_t* args, size_t nargs,
                         void* struct_ret_dest,
                         const InterpCrossModuleTables* cross_module_tables,
                         const InterpHandleRecords* handle_records) {
    InterpResult r; TrapReason reason = TrapReason::None;
    (void)run_top_level(thf, dispatch, ctx, ectx, args, nargs, struct_ret_dest,
                        cross_module_tables, handle_records, r, reason);
}

int64_t interpret_thin_i64_safe(const ThinFunction& thf,
                                const InterpDispatch& dispatch,
                                const CodeGenCtx& ctx,
                                context_t* ectx,
                                const int64_t* args, size_t nargs,
                                bool* trapped,
                                void* struct_ret_dest,
                                const InterpCrossModuleTables* cross_module_tables,
                                const InterpHandleRecords* handle_records) {
    // The interpreter uses C++ exceptions for traps: a "safe" call catches
    // InterpTrap + reports it (no setjmp needed — the exception IS the
    // recovery mechanism).
    *trapped = false;
    InterpResult r; TrapReason reason = TrapReason::None;
    if (!run_top_level(thf, dispatch, ctx, ectx, args, nargs, struct_ret_dest,
                       cross_module_tables, handle_records, r, reason)) {
        *trapped = true;
        return int64_t(reason);  // the trap reason ordinal (observable)
    }
    if (r.kind == InterpResult::K::Float) return int64_t(r.f);
    if (r.kind == InterpResult::K::Slice) return r.slice_ptr;
    return r.i;
}

bool interp_native_shape_typed(const NativeSig& sig) {
    std::vector<NativeArgVal> av;
    for (const Type& t : sig.params) {
        if (t.is_lambda || t.array_len > 0 || !t.struct_name.empty()) return false;
        if (t.is_slice) { av.push_back(classify_native_arg(&t, 0)); av.push_back(classify_native_arg(&type_i64(), 0)); }
        else av.push_back(classify_native_arg(&t, 0));
    }
    if (sig.ret.is_slice || sig.ret.is_lambda || sig.ret.array_len > 0 || !sig.ret.struct_name.empty()) return false;
    // A null function pointer: the dispatcher picks the shape and calls nothing of the native (NATIVE_FN, mixed_call).
    NativeCallResult r = call_native_typed(nullptr, sig, av.data(), av.size());
    return r.kind != NativeCallResult::K::Unsupported;
}

Loc interp_last_trap_loc() { return t_interp_trap_loc; }
bool interp_last_trap_ops(int64_t* a, int64_t* b) {
    if (t_interp_trap_nops != 2) return false;
    *a = t_interp_trap_ops[0]; *b = t_interp_trap_ops[1];
    return true;
}

} // namespace ember
