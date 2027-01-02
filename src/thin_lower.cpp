// thin_lower.cpp — Stage A c2: the AST -> ThinFunction lowering implementation.
//
// Mirrors src/codegen.cpp's CG::eval / CG::exec_stmt / CG::exec_block /
// compile_func mechanically, producing a ThinFunction (src/thin_ir.hpp) whose
// instructions are a value-equivalent IR for the same source. See thin_lower.hpp
// for the representation conventions and the correctness contract.
//
// LAZY MODE: mechanical lowering, no optimization. The prescan / frame-layout
// helpers (value_bytes, local_width_bytes, words_for_type, prescan_block,
// sum_bytes, count_*_temps_block, collect_defers) are
// reimplemented here because CG (in codegen.cpp) lives in an anonymous
// namespace and is not linkable. They are byte-for-byte mechanical copies of
// the CG helpers so the frame layout matches compile_func EXACTLY.
//
// DEPENDENCY NOTE: this TU links into ember_frontend (alongside codegen.cpp)
// because it calls Type methods (is_int/is_float/byte_size/...) defined in
// types.cpp and uses sema.hpp's StructLayoutTable / NativeSig. It includes
// context.hpp for TrapReason ordinals and codegen.hpp for CodeGenCtx.

#include "thin_lower.hpp"
#include "context.hpp"   // TrapReason
#include "checked_arith.hpp"
#include "sema.hpp"      // StructLayoutTable, StructLayout, NativeSig
#include "safety.hpp"
#include "ast_visitor.hpp"  // GA-LANG-01 unwind-pad analysis (shared with codegen.cpp)

#include <cassert>
#include <cstring>
#include <algorithm>
#include <array>
#include <deque>
#include <functional>
#include <limits>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "ast_cast.hpp"

#include <atomic>

namespace ember {

bool g_thin_lower_no_share = false;
int g_thin_lower_fault = 0;
std::atomic<uint64_t> g_thin_lower_shared_fns{0}, g_thin_lower_retried_fns{0}, g_thin_lower_scopes{0};

namespace {

// Bit-preserving uint64_t -> int64_t (matches codegen.cpp's bit_cast_i64).
static int64_t bit_cast_i64(uint64_t u) {
    int64_t i;
    std::memcpy(&i, &u, sizeof(i));
    return i;
}

inline int32_t round16(int32_t n) { return (n + 15) & ~15; }

// Maximum supported JIT stack frame size (64 MiB). Frame-extent arithmetic
// is done in int64_t/size_t + checked against this ceiling before the
// checked-cast back to int32_t, so a pathological/malformed IR that would
// overflow int32 frame offsets (wrapping to a tiny frame with huge negative
// offsets) is caught + rejected as a hard lowering error instead of
// miscompiling. 64 MiB is far beyond any real ember frame (largest test
// frames are a few KB) but small enough that int32 offsets stay valid.
static constexpr int64_t MAX_FRAME_SIZE = (int64_t(1) << 26);

// F78: the RUNTIME frame ceiling for a lowered function. Sema's per-frame
// budget (sema.cpp MAX_FRAME_BYTES, 32 KiB) only counts named locals; the
// lowering adds temporaries (spill slots, aggregate/element temps, string
// decrypt buffers) that it never sees. A frame past this cap is a hard
// lowering error. The cap is about the stack-depth budgets, not guard-page
// skipping: emit_x64 probes frames above 2 KiB and argument stashes above
// 1 KiB (TC43) and emit_arm64 probes large frames, so a big frame touches
// every page in order; but script-thread / coroutine depth budgets size
// the per-call worst case from this constant, so a larger frame would let
// deep recursion run a worker stack out before the StackOverflow depth trap
// fires. 128 KiB is ~10x the largest frame in the repo
// (self_hosted/parse.ember ~11 KiB) and well under the smallest script
// thread stack (512 KiB macOS std::thread).
// R3: the shared ceiling (thin_ir.hpp) — thread/coroutine depth budgets and
// the emitters' final-frame checks use the same constant.
static constexpr int64_t MAX_LOWERED_FRAME_BYTES = THIN_MAX_FRAME_BYTES;
// F78 (known leftover): encrypted string literals are decrypted per use site
// into a frame buffer of the literal's size. Those buffers are charged
// against the same 32 KiB budget sema applies to named locals, so a script
// cannot build a multi-MB frame out of (default-arg cloned) literals.
static constexpr int64_t MAX_STR_DECRYPT_BYTES = int64_t(32) * 1024;
// The most IR instructions one function may lower to: cleanups (defers) are written out again at every early exit, so the size of the
// result is not the size of the source. The largest function of the bundled games lowers to about 3,000.
static constexpr int64_t MAX_LOWERED_INSTRS = int64_t(1) << 17;

// Checked cast: int64 -> int32, clamped to MAX_FRAME_SIZE. Returns false
// (leaving *out = 0) if `v` exceeds the supported frame-size ceiling or the
// int32 range, so the caller can flag a hard lowering error.
inline bool checked_frame_cast(int64_t v, int32_t& out) {
    if (v < 0 || v > MAX_FRAME_SIZE) return false;
    out = static_cast<int32_t>(v);
    return true;
}

// The value descriptor returned by lower_expr. See thin_lower.hpp.
struct LoweredValue {
    enum Kind { Scalar, Slice, Aggregate } kind = Scalar;
    VReg vreg = 0;          // Scalar/float: the vreg. Slice: ptr vreg (len=vreg+1). Aggregate: 0.
    int32_t frame_off = 0;  // Aggregate: rbp-negative ABSOLUTE offset of the slot.
    const Type* ty = nullptr;
    // Slice/lambda pair only: true when BOTH vregs were produced by frame
    // loads (they have a durable 16-byte frame home and survive later calls /
    // register clobbers). K4: a pair that is not homed lives only in the
    // ABI result registers and must be homed (home_slice) before anything
    // else is lowered.
    bool homed = false;
};

// The names in scope and what each stands for. A block, a loop and an if-chain keep a copy of the map on entry and put it back on exit, so
// copying must cost nothing: the entries are never changed once another map may see them, a new entry goes in front of the older ones of its
// bucket, and a copy is the array of bucket heads. (With hash tables here, a function with many names and many blocks spent its time copying
// them.) The entries live in the lowerer's pool, until the function is done.
template <class V>
class ScopeMap {
public:
    struct Entry { size_t hash; const Entry* next; std::string name; V second; };
    using Pool = std::deque<Entry>;
    ScopeMap() = default;                       // empty; good for find and for being assigned to
    explicit ScopeMap(Pool* pool) : pool_(pool) {}
    const Entry* find(const std::string& n) const {
        const size_t h = std::hash<std::string>{}(n);
        for (const Entry* e = head_[h % kBuckets]; e; e = e->next)
            if (e->hash == h && e->name == n) return e;
        return nullptr;
    }
    static const Entry* end() { return nullptr; }
    size_t count(const std::string& n) const { return find(n) ? 1 : 0; }
    void set(const std::string& n, V v) {
        const size_t h = std::hash<std::string>{}(n);
        const Entry*& head = head_[h % kBuckets];
        pool_->push_back(Entry{h, head, n, std::move(v)});
        head = &pool_->back();
    }
private:
    static constexpr size_t kBuckets = 16;
    std::array<const Entry*, kBuckets> head_{};
    Pool* pool_ = nullptr;
};
using LocalOffsets = ScopeMap<int32_t>;
using LocalTypes = ScopeMap<const Type*>;

// What each vreg of the function being lowered is mapped to: the ids are dense from 1, so an array (grown in steps) with a mark for "nothing".
template <class V, V kNone>
class VregMap {
public:
    V get(VReg v) const { return size_t(v) < a_.size() ? a_[v] : kNone; }
    void set(VReg v, V x) {
        if (a_.size() <= size_t(v)) a_.resize(std::max(size_t(v) + 64, a_.size() * 2), kNone);
        a_[v] = x;
    }
private:
    std::vector<V> a_;
};

// One recorded defer site (mirrors CG::DeferSite).
struct DeferSite {
    const DeferStmt* stmt = nullptr;
    int32_t flag_offset = 0;
    LocalOffsets locals_at_decl;
    LocalTypes types_at_decl;
    bool lowered = false;   // the DeferStmt itself has been lowered (locals_at_decl captured)
};
struct CleanupScope {
    std::vector<size_t> reached_sites;
    // GA-LANG-01 unwind pad: the block's first direct defer installs an ordinary
    // TryCatch whose landing runs the block's flag-guarded defers and rethrows.
    const DeferStmt* pad_stmt = nullptr;   // install point (null = no pad for this block)
    bool repush = false;                   // a later direct defer may itself throw
    uint32_t pad_bb = UINT32_MAX;          // landing block, set once installed
    // Tier 3 GC: frame offsets of GC-pointer slots owned by locals declared in
    // this block, zeroed when the block exits so loop/block-scoped references
    // become immediately unreachable before a subsequent `gc_collect()`.
    std::vector<int32_t> gc_slots;
};

// Loop context for break/continue (mirrors CG::LoopCtx). is_switch = break-only.
struct LoopCtx {
    uint32_t cond_bb = 0;   // continue target (cond or step block)
    uint32_t exit_bb = 0;   // break target
    bool is_switch = false;
    size_t cleanup_depth = 0;
    int32_t try_depth = 0;  // active_try_depth at loop entry (break/continue unwind)
};

// The lowerer. One instance per function.
struct ThinLowerer {
    const CodeGenCtx& ctx;
    const FuncDecl& f;
    ThinFunction out;
    int lower_depth = 0;
    static constexpr int MAX_COMPILE_DEPTH = 4000;

    // --- vreg + block management ---
    VReg next_vreg = 1;     // 0 = invalid/none; allocate from 1
    VregMap<const Type*, nullptr> vreg_types;
    uint32_t cur_bb = 0;    // index of the block currently being filled

    // --- frame layout (mirrors CG) ---
    int32_t rbx_save_offset = -8;
    int32_t next_local_off = 0;          // grows downward
    int64_t instr_total = 0;             // instructions emitted for this function so far (see MAX_LOWERED_INSTRS)
    LocalOffsets::Pool local_pool;
    LocalTypes::Pool local_type_pool;
    LocalOffsets locals{&local_pool};
    LocalTypes local_types{&local_type_pool};
    int32_t struct_ret_ptr_offset = 0;
    int32_t arg_temps_base = 0;
    int32_t frame_size = 0;
    // Widest call's argument count (prescan). It only sizes the reserved
    // arg-temps area (arg_temps_base / frame.arg_temps_base): no emitter or
    // interpreter addresses that area, but ThinIRMutation treats a nonzero
    // arg_temps_base as "allocate below frame_size", so it is kept as is.
    // (Fu@429: the former write-only `makes_calls` flag is gone.)
    int max_args = 0;

    int32_t delptr_off = 0;   // shared rooted `delete` pointer slot (0 = not allocated)
    std::vector<std::shared_ptr<Type>> arr_temp_types;
    std::vector<std::shared_ptr<Type>> str_temp_types;

    // --- rodata (StringLit bytes) ---
    // (carried into out.rodata)

    // --- defer / cleanup ---
    std::vector<DeferSite> defer_sites;
    std::unordered_map<const DeferStmt*, size_t> defer_site_indices;
    std::vector<CleanupScope> cleanup_scopes;

    // Tier 4 try/catch: the number of active try handlers on the catch stack
    // at the current point (mirrors CG::active_try_depth). A return/break/
    // continue that exits one or more enclosing try bodies must pop
    // catch_depth by the delta before transferring control (mirrors CG's
    // emit_catch_unwind_to), or the catch stack leaks across calls (catch_depth
    // lives in the persistent context_t). The TryCatchStmt lowering pushes a
    // TryCatch (catch_depth++) + increments this; the normal-completion pop is
    // a CatchCleanup(imm=1) + the delta is decremented back.
    int32_t active_try_depth = 0;

    // GA-LANG-01: cleanup_scopes.size() recorded when each in-function handler
    // (explicit try body or unwind pad) is pushed; a `throw` statically runs the
    // scopes at or above handler_marks.back() before its Throw op.
    std::vector<size_t> handler_marks;
    int32_t unwind_off = 0;   // hidden i64 frame slot "__unwind$" (lazy)
    int32_t unwind_tag_off = 0; // GA-LANG-15: hidden i64 frame slot for thrown_type_id (lazy)
    int32_t unwind_payload_off = 0; // GA-LANG-13 Slice 2: SavedThrownPayload slot (lazy)
    struct PendingPad {
        uint32_t bb; std::vector<size_t> sites; bool repush; int32_t depth;
        std::unordered_set<std::string> byref;
    };
    std::vector<PendingPad> pending_pads;

    // --- loops ---
    // NOTE (F12): the ThinIR lowering has no loop "pin". The tree-walker's
    // Item-E pin keeps a hot scalar in rbx; in the IR it was only a LoadFrame
    // from the OUTER binding's slot matched by NAME, so a loop-body local that
    // shadowed the pinned name was read from the outer slot with the inner
    // type (a slice shadow forged {ptr,len} from two script integers). Every
    // Ident read now resolves through `locals` (the innermost binding).
    std::vector<LoopCtx> loops;

    // --- obf ---
    ObfOptions obf;
    bool non_serializable = false;
    std::string non_serializable_reason;
    // Fail-closed lowering error (K3 / F13 / F98 / F122): an lvalue/rvalue
    // shape the lowering cannot address, or an internal inconsistency, must
    // NEVER lower to VReg 0, a dropped store or an 8-byte scalar move of an
    // aggregate. fail() sets non_serializable — run() then discards the IR:
    // a hard compile error on arm64/WASM (no fallback), the tree-walker on
    // x86 — and records the FIRST hard-failure reason, overriding the soft
    // informational reasons (lambda env / cross-module handle notes) that
    // set non_serializable_reason without the flag.
    bool lowering_failed = false;
    void fail(const std::string& why) {
        non_serializable = true;
        if (!lowering_failed) {
            non_serializable_reason = "IR lowering: " + why;
            lowering_failed = true;
        }
    }

    // #20 lambda capture map (set when compiling a synthetic lambda fn body):
    // capture name -> (byte offset within env, type, by_ref). The env_ptr is
    // the __env param (params[0]), whose frame slot offset is lambda_env_off.
    // The Ident lowering loads a capture as: load env_ptr from
    // [frame + lambda_env_off], then load the value at [env_ptr + offset].
    // A by_ref capture's env slot holds a POINTER to the captured variable's
    // storage (not a copy), so the read is a DOUBLE dereference (load ptr from
    // [env_ptr+offset], then load value from [ptr]) and a write stores THROUGH
    // the pointer. Mirrors CG::compiling_lambda / lambda_captures /
    // lambda_env_off (codegen.cpp:177-180).
    bool compiling_lambda = false;
    struct CaptureInfo { int32_t offset; const Type* ty; bool by_ref; };
    std::unordered_map<std::string, CaptureInfo> lambda_captures;
    // Tier 3 GC by-ref shared mutable cells: names of locals/params in THIS
    // function whose frame slot holds a GC cell pointer (`cell_ptr`, 8 bytes)
    // instead of the value directly (active only when ctx.use_gc_env).
    std::unordered_set<std::string> byref_cell_locals;
    // GC-rooted expression temporaries (__newobj$, __newret$, __envptr$,
    // __envptrt$, __addr$, __slhome$) cleared right after each statement
    // completes so dead expression temps never falsely pin objects across a
    // mid-function `gc_collect()`.
    std::vector<int32_t> stmt_gc_temps;
    void emit_zero_gc_slot(int32_t off, Loc loc) {
        VReg z = new_vreg(&type_i64());
        ThinInstr& zi = emit(ThinOp::ConstInt, z, 0, 0, loc);
        zi.imm.i = 0; zi.meta.type = &type_i64(); zi.meta.width = 8;
        ThinInstr& st = emit(ThinOp::StoreFrame, 0, z, 0, loc);
        st.meta.frame_off = off; st.meta.type = &type_i64(); st.meta.width = 8;
    }
    void flush_stmt_gc_temps(Loc loc) {
        if (!ctx.use_gc_env || stmt_gc_temps.empty()) return;
        for (int32_t off : stmt_gc_temps) emit_zero_gc_slot(off, loc);
        stmt_gc_temps.clear();
    }
    int32_t lambda_env_off = 0;  // frame slot offset of the __env param

    ThinLowerer(const CodeGenCtx& c, const FuncDecl& fn, bool allow_share = true) : ctx(c), f(fn) {
        obf = c.obf;
        // Statement scopes (BlockStmt::tc_scope) share frame bytes only where nothing can stretch a value past its
        // statement: no IR pass manager or inliner (cse, licm and inlining move or reuse values across statements)
        // and no GC roots in the frame. Else the layout is the one every function had before.
        share_slots = allow_share && !c.pass_manager && !c.inline_funcs && !c.use_gc_env && !g_thin_lower_no_share;
    }

    // ─────────────── reusable temporaries of list and map statements ───────────────
    //
    // The code sema writes for ONE statement on a list or a map (a walk, push, put, a copy) sits in a BlockStmt with
    // tc_scope set. Everything it keeps in the frame (hidden `let`s, value homes, the home of every vreg) is dead when that
    // block ends, so the next statement, and a sibling block, takes the same bytes. The rule:
    //   * the extent of a scope is its own slots plus the LARGEST of its nested scopes: a nested scope (a walk inside the
    //     body of a walk, a copy inside a loop body) starts AFTER the slots its parent already holds, never on them;
    //   * a slot goes back to the pool only when its scope has closed;
    //   * only memory the lowering itself writes and reads is pooled (a let, a slice home, an address home); a user
    //     aggregate, a string or array literal buffer, a lambda environment or a view target never is, because a view of it
    //     may outlive the statement;
    //   * every vreg remembers the scope it was made in. Before the homes of the vregs are laid out, every use is checked:
    //     a vreg used outside the scope subtree it was made in (a later pass, a join, a lowering cache) makes the lowering
    //     start over with sharing off, so a layout the check cannot prove is never used.
    bool share_slots = false;
    bool share_violation = false;
    uint32_t cur_scope = 0;
    struct TcScopeInfo {
        uint32_t parent = 0;
        std::vector<std::pair<int32_t, std::string>> pooled;   // slots handed out while the scope was open
        std::vector<int32_t> pooled_bytes;                     // their sizes (the poison control writes over them)
    };
    // test control 3 (g_thin_lower_fault): when a scope closes, every byte it held is written over, so a value that is read
    // after its statement shows as a wrong result even where the next statement happens to put the same value there.
    struct PoisonSite { uint32_t bi; size_t ii; VReg v; int32_t word; };
    std::vector<PoisonSite> poison_sites;
    int32_t poison_scratch = 0;
    std::vector<TcScopeInfo> tc_scopes = std::vector<TcScopeInfo>(1);   // [0] = no scope
    std::unordered_map<std::string, std::vector<int32_t>> free_pool;    // class -> free slots
    std::vector<uint32_t> vreg_scope;                                   // vreg -> scope it was made in
    void note_vreg_scope(VReg v) {
        if (!share_slots) return;
        if (vreg_scope.size() <= size_t(v)) vreg_scope.resize(size_t(v) + 64, 0);
        vreg_scope[v] = cur_scope;
    }
    uint32_t scope_of_vreg(VReg v) const { return size_t(v) < vreg_scope.size() ? vreg_scope[v] : 0; }
    bool scope_encloses(uint32_t outer, uint32_t inner) const {   // outer == inner, or outer contains inner
        if (outer == 0) return true;
        for (uint32_t s = inner; s != 0; s = tc_scopes[s].parent)
            if (s == outer) return true;
        return false;
    }
    void open_tc_scope() {
        TcScopeInfo si; si.parent = cur_scope;
        tc_scopes.push_back(std::move(si));
        const uint32_t id = uint32_t(tc_scopes.size() - 1);
        // fault control (tests only): the nested scope may take the slots its parent still holds
        if (g_thin_lower_fault == 1 && cur_scope != 0)
            for (auto& pr : tc_scopes[cur_scope].pooled) free_pool[pr.second].push_back(pr.first);
        cur_scope = id;
    }
    void close_tc_scope() {
        const uint32_t closing = cur_scope;
        for (auto& pr : tc_scopes[closing].pooled) free_pool[pr.second].push_back(pr.first);
        cur_scope = tc_scopes[closing].parent;
        if (g_thin_lower_fault == 3 && !lowering_failed && cur_block().term.kind == TermKind::None) emit_scope_poison(closing);
    }
    void emit_scope_poison(uint32_t closing) {
        if (poison_scratch == 0) poison_scratch = alloc_temp(&type_i64());
        VReg pv = new_vreg(&type_i64());
        ThinInstr& c = emit(ThinOp::ConstInt, pv, 0, 0, Loc{});
        c.imm.i = 0x5A5A5A5A5A5A5A5All; c.meta.type = &type_i64(); c.meta.width = 8;
        auto store = [&](int32_t off) {
            ThinInstr& st = emit(ThinOp::StoreFrame, 0, pv, 0, Loc{});
            st.meta.frame_off = off; st.meta.type = &type_i64(); st.meta.width = 8; st.meta.field_off = 1;
        };
        const std::vector<std::pair<int32_t, std::string>> slots = tc_scopes[closing].pooled;
        const std::vector<int32_t> sizes = tc_scopes[closing].pooled_bytes;
        for (size_t i = 0; i < slots.size(); ++i)
            for (int32_t k = 0; k + 8 <= sizes[i]; k += 8) store(slots[i].first + k);
        // the homes of the scope's vregs are known only after the layout: placeholders now, patched there
        for (VReg v = 1; v < next_vreg; ++v) {
            if (scope_of_vreg(v) != closing) continue;
            for (int32_t w = 0; w < 2; ++w) {
                store(poison_scratch);
                poison_sites.push_back({cur_bb, cur_block().instrs.size() - 1, v, w});
            }
        }
    }
    // A frame slot for a value the lowering writes and reads itself: pooled while a statement scope is open.
    int32_t alloc_scoped(const Type* t) {
        if (!share_slots || cur_scope == 0) return alloc_temp(t);
        const std::string key = std::to_string(local_width_bytes(t, ctx.structs)) + ":" + (t ? t->to_string() : std::string());
        auto& fl = free_pool[key];
        int32_t off;
        if (!fl.empty()) { off = fl.back(); fl.pop_back(); }
        else { off = alloc_temp(t); if (lowering_failed) return off; }
        tc_scopes[cur_scope].pooled.push_back({off, key});
        tc_scopes[cur_scope].pooled_bytes.push_back(local_width_bytes(t, ctx.structs));
        return off;
    }

    // ─────────────── type helpers (mechanical copies of CG) ───────────────

    // F32 (round 2, RC31): a by-value script struct is ALWAYS prim == Void
    // (not a slice / lambda / fixed array); an opaque host handle is prim ==
    // I64 with a struct_name. Classify by both, exactly like sema's
    // is_registered_struct and codegen.cpp's is_struct_value_type, so a
    // handle type whose name also names a struct can never take the
    // by-value convention, a struct size or the hidden-pointer return here
    // (sema rejects the collision; validate_lowered_ir refuses it too).
    static bool is_struct_value_type(const Type* t, const StructLayoutTable* structs) {
        return t && structs && t->prim == Prim::Void && !t->is_slice && !t->is_lambda &&
               t->array_len == 0 && !t->struct_name.empty() && structs->count(t->struct_name) != 0;
    }
    static int32_t value_bytes(const Type* t, const StructLayoutTable* structs) {
        if (!t) return 8;
        if (t->is_slice || t->is_lambda) return 16;
        if (t->array_len > 0)
            return int32_t(t->array_len) * value_bytes(t->elem.get(), structs);
        if (is_struct_value_type(t, structs)) {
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
    static int32_t local_width_bytes(const Type* t, const StructLayoutTable* structs) {
        if (t && (t->is_slice || t->is_lambda || t->array_len > 0 ||
                  is_struct_value_type(t, structs)))
            return value_bytes(t, structs);
        return 8;
    }
    static int32_t words_for_type(const Type* t, const StructLayoutTable* structs) {
        if (t && (t->is_slice || t->is_lambda)) return 2;
        if (is_struct_value_type(t, structs) || (t && t->array_len > 0 && !t->is_slice)) {
            return (value_bytes(t, structs) + 7) / 8;
        }
        return 1;
    }
    static int int_bits(const Type* t) {
        if (!t) return 64;
        switch (t->prim) {
        case Prim::I8: case Prim::U8: return 8;
        case Prim::I16: case Prim::U16: return 16;
        case Prim::I32: case Prim::U32: return 32;
        default: return 64;
        }
    }
    bool is_registered_struct_ty(const Type* t) const {
        return is_struct_value_type(t, ctx.structs);
    }
    bool returns_struct_by_ptr() const {
        return is_by_value_aggregate(f.ret.get());
    }
    int32_t struct_size(const Type* t) const {
        if (!is_struct_value_type(t, ctx.structs)) return 0;
        auto it = ctx.structs->find(t->struct_name);
        return it == ctx.structs->end() ? 0 : it->second.size;
    }
    int32_t agg_size(const Type* t) const {
        return is_by_value_aggregate(t) ? value_bytes(t, ctx.structs) : 0;
    }
    // Look up a native binding by name from ctx.natives (mirrors CG::native_named).
    const NativeSig* native_named(const std::string& name) const {
        if (!ctx.natives || name.empty()) return nullptr;
        auto it = ctx.natives->find(name);
        return it == ctx.natives->end() ? nullptr : &it->second;
    }

    // ─────────────── locals + temp allocation (mirrors CG) ───────────────

    // A slot for the name `n`, which the code that follows can look up.
    int32_t alloc_local(const std::string& n, const Type* t) {
        const int32_t off = alloc_temp(t);
        locals.set(n, off);
        local_types.set(n, t);
        return off;
    }
    // A slot without a name.
    int32_t alloc_raw_bytes(int32_t bytes) {
        int32_t width = (bytes + 7) & ~7;
        if (width <= 0) width = 8;
        int64_t acc = int64_t(next_local_off) + int64_t(width);
        if (acc > MAX_FRAME_SIZE) {
            fail("stack frame exceeds supported maximum (local/temp allocation overflow)");
            next_local_off = int32_t(MAX_FRAME_SIZE);
            return -int32_t(MAX_FRAME_SIZE);
        }
        next_local_off = int32_t(acc);
        return -next_local_off;
    }
    bool is_payload_enum_ty(const Type* t) const {
        return t && is_registered_struct_ty(t) &&
               ctx.structs->at(t->struct_name).is_payload_enum;
    }
    int32_t alloc_temp(const Type* t) {
        int32_t width = local_width_bytes(t, ctx.structs);
        // Accumulate in int64 + check against MAX_FRAME_SIZE before assigning
        // back to the int32 next_local_off, so a pathological count of locals
        // (or a malformed huge array type) overflows loudly instead of wrapping
        // next_local_off to a small positive value (which would make `off`
        // point into the caller's frame). On overflow, set non_serializable so
        // the function bails to the tree-walker (x86) / hard error (arm64).
        int64_t acc = int64_t(next_local_off) + int64_t(width);
        if (acc > MAX_FRAME_SIZE) {
            fail("stack frame exceeds supported maximum (local/temp allocation overflow)");
            next_local_off = int32_t(MAX_FRAME_SIZE);  // poison: any further alloc also fails
            return -int32_t(MAX_FRAME_SIZE);
        }
        next_local_off = int32_t(acc);
        int32_t off = -next_local_off;
        if (t && !t->is_slice && !t->is_lambda && (t->array_len > 0 || (t->prim == Prim::Void && !t->struct_name.empty())))
            out.frame.agg_exts.push_back({off, width});
        // Precise GC: record every GC-pointer byte offset inside this local
        // (`*T`, `lambda` env_ptr, and recursively through structs/arrays).
        if (ctx.use_gc_env && t) {
            std::vector<int32_t> gc_offs;
            collect_gc_ref_offsets(t, off, ctx.structs, gc_offs);
            for (int32_t go : gc_offs) add_gc_ptr_slot(go);
        }
        return off;
    }
    // Operand shapes `delete` resolves once as a place (read, null, free); mirrors
    // store_target_addressable in codegen.cpp.
    static bool delete_target_addressable(const Expr& ex) {
        if (ast_as<const Ident*>(&ex)) return true;
        if (ast_as<const DerefExpr*>(&ex)) return true;
        if (auto* fl = ast_as<const FieldExpr*>(&ex)) {
            if (fl->base && fl->base->ty && fl->base->ty->is_gc_ref) return true;
            return fl->base && delete_target_addressable(*fl->base);
        }
        if (auto* ix = ast_as<const IndexExpr*>(&ex)) {
            if (!ix->base) return false;
            if (ix->base->ty && ix->base->ty->is_slice) return true;
            return delete_target_addressable(*ix->base);
        }
        return false;
    }
    // Conservative check: true if evaluating `x` could trigger a GC collection,
    // allocate a heap object, or run unknown code (mirrors codegen.cpp's
    // expr_may_collect; non-overloaded BinExprs and `no_gc` natives cannot).
    bool expr_may_collect(const Expr& x) const {
        bool found = false;
        AstVisitor v;
        v.ef = [&](const Expr& n) {
            if (found) return;
            if (auto* c = ast_as<const CallExpr*>(&n)) {
                if (c->elided) return;
                if (c->is_native && ctx.natives && !c->native_binding_name.empty()) {
                    auto it = ctx.natives->find(c->native_binding_name);
                    if (it != ctx.natives->end() && it->second.no_gc) return;
                }
                found = true;
                return;
            }
            if (auto* b = ast_as<const BinExpr*>(&n)) { if (b->is_overload) found = true; return; }
            if (ast_as<const IntLit*>(&n) || ast_as<const FloatLit*>(&n) || ast_as<const BoolLit*>(&n) ||
                ast_as<const NullLit*>(&n) || ast_as<const Ident*>(&n) || ast_as<const UnaryExpr*>(&n) ||
                ast_as<const CastExpr*>(&n) || ast_as<const TernaryExpr*>(&n) ||
                ast_as<const IndexExpr*>(&n) || ast_as<const FieldExpr*>(&n) || ast_as<const ViewExpr*>(&n) ||
                ast_as<const DerefExpr*>(&n) || ast_as<const SizeofExpr*>(&n) || ast_as<const OffsetofExpr*>(&n) ||
                ast_as<const EnumAccessExpr*>(&n) || ast_as<const FnHandleExpr*>(&n)) return;
            found = true;   // NewExpr, LambdaExpr, StringLit, StructLit, ArrayLit, AssignExpr, anything unknown
        };
        v.expr(x);
        return found;
    }
    // Record a frame slot (rbp-relative ABSOLUTE negative offset) holding a GC
    // object pointer into the frame plan's gc_ptr_frame_offs (dedup'd). No-op
    // when precise GC is off (use_gc_env false). Consumed by emit (c3) to build
    // the CompiledFn's GcFrameMap.
    void add_gc_ptr_slot(int32_t off) {
        if (!ctx.use_gc_env) return;
        for (int32_t o : out.frame.gc_ptr_frame_offs) if (o == off) return;  // dedup
        out.frame.gc_ptr_frame_offs.push_back(off);
    }
    int32_t alloc_struct_temp(const Type* t) {
        return alloc_temp(t);
    }
    // ── RC30: reusable aggregate VALUE temps ──
    // A struct / fixed-array value temp (a call result, a struct argument's
    // source, an element / global copy, a ternary join) used to get its own
    // frame bytes at every textual site, so a function with many struct-value
    // sites of a big struct exceeded THIN_MAX_FRAME_BYTES on arm64 / x86 IR /
    // WASM while the tree-walker (which pools its temps) compiled it.
    //
    // Pooling is CONSERVATIVE (the slot is never handed out twice while live):
    //  * acquire_value_temp() hands out a free slot of at least the value's
    //    size, or a fresh one; the slot is LIVE until released.
    //  * release_value_temp(off) is called ONLY by a consumer that has just
    //    emitted the temp's sole whole-value use: the CopyBytes that copies
    //    it out (let / ternary arm / discarded expression statement) or the
    //    call instruction that passes it as a struct argument. A release of an
    //    offset that is not a live pooled temp (a named local, an interior
    //    field offset, a dedicated temp) is a no-op.
    //  * every other use — a field / element / view / slice of the temp, a
    //    for-each or match over it — never releases it, so the slot stays
    //    dedicated for the rest of the function (a view into it can outlive
    //    the statement: `let v: i64[] = (c ? p : q).a[..];`).
    // Every producer fully writes the temp before any read in the same use
    // window, so a reused slot never exposes a previous window's bytes as a
    // value (padding bytes are never read as a value).
    std::unordered_map<int32_t, int32_t> pooled_reserved;   // off -> reserved bytes
    std::vector<std::pair<int32_t, int32_t>> free_value_temps;  // {off, reserved}
    std::unordered_set<int32_t> live_value_temps;
    int32_t acquire_value_temp(const Type* t) {
        if (!is_by_value_aggregate(t))
            return alloc_temp(t);
        const int32_t need = local_width_bytes(t, ctx.structs);
        size_t best = free_value_temps.size();
        for (size_t i = 0; i < free_value_temps.size(); ++i)
            if (free_value_temps[i].second >= need &&
                (best == free_value_temps.size() ||
                 free_value_temps[i].second < free_value_temps[best].second))
                best = i;
        if (best != free_value_temps.size()) {
            const int32_t off = free_value_temps[best].first;
            free_value_temps.erase(free_value_temps.begin() + std::ptrdiff_t(best));
            live_value_temps.insert(off);
            if (ctx.use_gc_env && t) {   // a reused slot now holds this type's GC words: they are roots too
                std::vector<int32_t> gc_offs;
                collect_gc_ref_offsets(t, off, ctx.structs, gc_offs);
                for (int32_t go : gc_offs) add_gc_ptr_slot(go);
            }
            return off;
        }
        const int32_t off = alloc_temp(t);
        if (lowering_failed) return off;  // frame overflow: never pool the poison offset
        pooled_reserved[off] = need;
        live_value_temps.insert(off);
        return off;
    }
    void release_value_temp(int32_t off) {
        auto it = live_value_temps.find(off);
        if (it == live_value_temps.end()) return;  // not a live pooled temp
        live_value_temps.erase(it);
        free_value_temps.push_back({off, pooled_reserved[off]});
    }
    // One shared 8-byte home for the chunk VRegs of copy_addr_to_frame: each
    // chunk value is stored by the very next instruction, so no two chunk
    // values are ever live at once (a per-VReg spill slot cost 8 frame bytes
    // per 8 bytes copied: a 6 KB element read added ~6 KB of homes).
    int32_t chunk_home_off = 0;
    int32_t alloc_arr_temp(const Type* elem, uint32_t count) {
        auto bt = std::make_shared<Type>(*elem);
        Type t; t.prim = elem->prim; t.array_len = count; t.elem = bt;
        arr_temp_types.push_back(std::make_shared<Type>(std::move(t)));
        return alloc_temp(arr_temp_types.back().get());
    }
    int64_t str_decrypt_bytes = 0;  // F78: per-function decrypt-buffer total
    int32_t alloc_str_temp(int64_t baked_len) {
        str_decrypt_bytes += baked_len < 0 ? 0 : baked_len;
        if (baked_len < 0 || str_decrypt_bytes > MAX_STR_DECRYPT_BYTES) {
            fail("string literals in this function need " +
                 std::to_string(str_decrypt_bytes) + " bytes of stack decrypt buffers "
                 "(limit " + std::to_string(MAX_STR_DECRYPT_BYTES) + "); use fewer/smaller "
                 "literals or split the function");
            baked_len = 1;  // keep the frame small; the function will not be emitted
        }
        auto bt = std::make_shared<Type>(make_prim(Prim::U8));
        Type t; t.prim = Prim::U8; t.array_len = uint32_t(baked_len); t.elem = bt;
        str_temp_types.push_back(std::make_shared<Type>(std::move(t)));
        return alloc_temp(str_temp_types.back().get());
    }
    // #20: alloc a frame temp of `env_size` (rounded to 8) bytes for a lambda's
    // stack env (a fixed-array-of-u8 backing, mirroring CG's __envtmp$N).
    int32_t alloc_env_temp(int32_t env_size) {
        int32_t rounded = (env_size + 7) & ~7;
        auto bt = std::make_shared<Type>(make_prim(Prim::U8));
        Type t; t.prim = Prim::U8; t.array_len = uint32_t(rounded); t.elem = bt;
        arr_temp_types.push_back(std::make_shared<Type>(std::move(t)));
        return alloc_temp(arr_temp_types.back().get());
    }

    uint32_t append_rodata(const uint8_t* data, size_t size) {
        uint32_t off = uint32_t(out.rodata.size());
        out.rodata.insert(out.rodata.end(), data, data + size);
        return off;
    }

    // ─────────────── vreg + block helpers ───────────────

    VReg new_vreg(const Type* ty = nullptr) {
        VReg v = next_vreg++;
        note_vreg_scope(v);
        if (ty) vreg_types.set(v, ty);
        return v;
    }
    // Allocate a slice's two consecutive vregs; return the ptr vreg (len = v+1).
    VReg new_slice_vregs(const Type* ty) {
        VReg ptr = next_vreg++;
        VReg len = next_vreg++;  // consecutive
        note_vreg_scope(ptr); note_vreg_scope(len);
        if (ty) { vreg_types.set(ptr, ty); vreg_types.set(len, &type_i64()); }
        return ptr;
    }

    ThinBlock& cur_block() { return out.blocks[cur_bb]; }
    // Allocate a new (empty, unsealed) block and return its id. Does NOT switch the
    // current block — call enter_block() to start filling it. This lets a caller
    // allocate branch targets, seal the current block with a term that names them,
    // then enter each target in turn.
    uint32_t new_block() {
        ThinBlock b;
        b.id = uint32_t(out.blocks.size());
        out.blocks.push_back(std::move(b));
        return b.id;
    }
    // Start filling an already-allocated block. The block must be unsealed.
    void enter_block(uint32_t id) { cur_bb = id; }
    // Allocate a new block AND enter it (the common "continue lowering into a fresh
    // block" case). Returns the new block's id.
    uint32_t new_and_enter() { uint32_t id = new_block(); cur_bb = id; return id; }
    // Push an instr into the current block and return a reference. NOTE: the
    // reference is only valid until the next push into this block's instrs vector
    // (a push may reallocate). Populate the instr fully BEFORE any other emit.
    ThinInstr& emit(ThinOp op, VReg dst = 0, VReg src1 = 0, VReg src2 = 0, Loc loc = {}) {
        if (++instr_total == MAX_LOWERED_INSTRS + 1)
            fail("the function needs more than " + std::to_string(MAX_LOWERED_INSTRS) + " IR instructions; split the function");
        std::vector<ThinInstr>& v = cur_block().instrs;
        if (v.capacity() == 0) v.reserve(6);   // an instruction is large to move: not through 1, 2 and 4
        ThinInstr& in = v.emplace_back();
        in.op = op; in.dst = dst; in.src1 = src1; in.src2 = src2; in.loc = loc; in.tc_scope = cur_scope;
        return in;
    }
    void set_term_jmp(uint32_t target) {
        ThinTerm t; t.kind = TermKind::Jmp; t.target = target; t.tc_scope = cur_scope;
        cur_block().term = t;
    }
    void set_term_branch(VReg cond, uint32_t tt, uint32_t ft) {
        ThinTerm t; t.kind = TermKind::Branch; t.cond = cond; t.target = tt; t.false_target = ft; t.tc_scope = cur_scope;
        cur_block().term = t;
    }
    void set_term_return(VReg ret) {
        ThinTerm t; t.kind = TermKind::Return; t.ret = ret; t.tc_scope = cur_scope;
        cur_block().term = t;
    }
    void set_term_trap(uint8_t reason, Loc loc = Loc{}, uint32_t text = 0) {
        ThinTerm t; t.kind = TermKind::Trap; t.trap_reason = reason; t.loc = loc; t.trap_text = text; t.tc_scope = cur_scope;
        cur_block().term = t;
    }

    // ─────────────── else-if chains (iterative) ───────────────
    // An `else if` chain is stored as nested IfStmts: an arm's else_b holds
    // exactly one statement, the next arm's IfStmt (the same link test as
    // ~IfStmt in ast.hpp; `else { if (..) {..} }` has the same AST shape).
    // The parser and sema follow the chain iteratively, so every per-statement
    // walker below does too: recursing through prescan_block/prescan_stmt
    // (or lower_block/lower_stmt) cost two depth levels per arm, so under the
    // WASM depth cap (256, safety::platform_depth_cap) a 130-arm chain was
    // rejected with "recursion depth exceeded in thin_lower::...". Visiting
    // the arms in a loop is equivalent: the wrapping else block holds no
    // statement but the next arm, so it declares nothing and reaches no defer.
    static const IfStmt* else_if_next(const IfStmt& is) {
        if (!is.has_else || is.else_b.stmts.size() != 1) return nullptr;
        return ast_as<const IfStmt*>(is.else_b.stmts[0].get());
    }
    // walk_if over a whole chain, in the recursive walk's order: each arm's
    // cond then then_b, then the final plain else block (if any) once.
    template <typename CondFn, typename BlockFn>
    static void walk_if_chain(const IfStmt& first, CondFn cond_fn, BlockFn block_fn) {
        for (const IfStmt* is = &first; is; ) {
            cond_fn(*is->cond);
            block_fn(is->then_b);
            if (!is->has_else) return;
            if (const IfStmt* next = else_if_next(*is)) { is = next; continue; }
            block_fn(is->else_b);
            return;
        }
    }

    // ─────────────── prescans (mechanical copies of CG) ───────────────

    void prescan_block(const Block& b) {
        safety::DepthGuard guard(lower_depth, MAX_COMPILE_DEPTH, "thin_lower::prescan_block");
        for (auto& s : b.stmts) prescan_stmt(*s);
    }
    void prescan_stmt(const Stmt& s) {
        safety::DepthGuard guard(lower_depth, MAX_COMPILE_DEPTH, "thin_lower::prescan_stmt");
        // static_assert is fully resolved at sema and produces NO runtime code;
        // every statement walker skips it (mirrors the elided assert_eq_* path).
        if (ast_as<const StaticAssertStmt*>(&s)) return;
        if (auto* ls = ast_as<const LetStmt*>(&s)) { if (ls->init) prescan_expr(*ls->init); return; }
        if (auto* es = ast_as<const ExprStmt*>(&s)) { prescan_expr(*es->expr); return; }
        if (auto* rs = ast_as<const ReturnStmt*>(&s)) { if (rs->value) prescan_expr(*rs->value); return; }
        if (auto* ds = ast_as<const DeferStmt*>(&s)) { prescan_expr(*ds->expr); return; }
        if (auto* is = ast_as<const IfStmt*>(&s)) {
            walk_if_chain(*is, [&](const Expr& e){ prescan_expr(e); }, [&](const Block& b){ prescan_block(b); });
            return;
        }
        if (auto* ws = ast_as<const WhileStmt*>(&s)) { prescan_expr(*ws->cond); prescan_block(ws->body); return; }
        if (auto* ds = ast_as<const DoWhileStmt*>(&s)) { prescan_block(ds->body); prescan_expr(*ds->cond); return; }
        if (auto* fe = ast_as<const ForEachStmt*>(&s)) { prescan_expr(*fe->iter); prescan_block(fe->body); return; }
        if (auto* ms = ast_as<const MatchStmt*>(&s)) {
            prescan_expr(*ms->subject);
            for (auto& arm : ms->arms) {
                if (arm.guard) prescan_expr(*arm.guard);
                prescan_block(arm.body);
            }
            return;
        }
        if (auto* fs = ast_as<const ForStmt*>(&s)) {
            if (fs->init) prescan_stmt(*fs->init);
            if (fs->cond) prescan_expr(*fs->cond);
            if (fs->step) prescan_expr(*fs->step);
            prescan_block(fs->body); return;
        }
        if (auto* bs = ast_as<const BlockStmt*>(&s)) { prescan_block(bs->block); return; }
        if (auto* sw = ast_as<const SwitchStmt*>(&s)) {
            prescan_expr(*sw->subject);
            for (auto& c : sw->cases) prescan_block(c.body);
            return;
        }
        // Tier 4: try/catch recurses both bodies; throw prescans its expr.
        if (auto* tc = ast_as<const TryCatchStmt*>(&s)) {
            prescan_block(tc->try_body);
            for (const auto& cc : tc->catches) prescan_block(cc.body);
            return;
        }
        if (auto* th = ast_as<const ThrowStmt*>(&s)) {
            if (th->value) prescan_expr(*th->value);
            return;
        }
        // #21 coroutines (Phase 8): yield lowers to a 1-arg __ember_coro_yield
        // native call, so it makes calls + needs a 1-word arg-spill area.
        if (auto* ys = ast_as<const YieldStmt*>(&s)) {
            max_args = std::max(max_args, 1);
            if (ys->value) prescan_expr(*ys->value);
            return;
        }
    }
    void prescan_expr(const Expr& ex) {
        safety::DepthGuard guard(lower_depth, MAX_COMPILE_DEPTH, "thin_lower::prescan_expr");
        if (auto* c = ast_as<const CallExpr*>(&ex)) {
            max_args = std::max(max_args, int(c->args.size()));
            for (auto& a : c->args) prescan_expr(*a);
            return;
        }
        if (auto* b = ast_as<const BinExpr*>(&ex)) { prescan_expr(*b->lhs); prescan_expr(*b->rhs); return; }
        if (auto* u = ast_as<const UnaryExpr*>(&ex)) { prescan_expr(*u->operand); return; }
        if (auto* c = ast_as<const CastExpr*>(&ex)) { prescan_expr(*c->operand); return; }
        if (auto* t = ast_as<const TernaryExpr*>(&ex)) { prescan_expr(*t->cond); prescan_expr(*t->then_e); prescan_expr(*t->else_e); return; }
        if (auto* a = ast_as<const AssignExpr*>(&ex)) { prescan_expr(*a->value); if (a->target) prescan_expr(*a->target); return; }
    }

    void count_struct_temps_block(const Block& b, int32_t& total) {
        safety::DepthGuard guard(lower_depth, MAX_COMPILE_DEPTH, "thin_lower::count_struct_temps_block");
        for (auto& s : b.stmts) count_struct_temps_stmt(*s, total);
    }
    void count_struct_temps_stmt(const Stmt& s, int32_t& total) {
        safety::DepthGuard guard(lower_depth, MAX_COMPILE_DEPTH, "thin_lower::count_struct_temps_stmt");
        if (ast_as<const StaticAssertStmt*>(&s)) return;
        if (auto* ls = ast_as<const LetStmt*>(&s)) { if (ls->init) count_struct_temps_expr(*ls->init, total); return; }
        if (auto* es = ast_as<const ExprStmt*>(&s)) { count_struct_temps_expr(*es->expr, total); return; }
        if (auto* rs = ast_as<const ReturnStmt*>(&s)) {
            if (rs->value && returns_struct_by_ptr()) {
                if ((ast_as<const StructLit*>(rs->value.get()) || ast_as<const ArrayLit*>(rs->value.get())) &&
                    rs->value->ty && is_by_value_aggregate(rs->value->ty))
                    total += value_bytes(rs->value->ty, ctx.structs);
            }
            if (rs->value) count_struct_temps_expr(*rs->value, total);
            return;
        }
        if (auto* ds = ast_as<const DeferStmt*>(&s)) { count_struct_temps_expr(*ds->expr, total); return; }
        if (auto* is = ast_as<const IfStmt*>(&s)) {
            walk_if_chain(*is, [&](const Expr& e){ count_struct_temps_expr(e, total); }, [&](const Block& b){ count_struct_temps_block(b, total); });
            return;
        }
        if (auto* ws = ast_as<const WhileStmt*>(&s)) { count_struct_temps_expr(*ws->cond, total); count_struct_temps_block(ws->body, total); return; }
        if (auto* ds = ast_as<const DoWhileStmt*>(&s)) { count_struct_temps_block(ds->body, total); count_struct_temps_expr(*ds->cond, total); return; }
        if (auto* fe = ast_as<const ForEachStmt*>(&s)) { count_struct_temps_expr(*fe->iter, total); count_struct_temps_block(fe->body, total); return; }
        if (auto* ms = ast_as<const MatchStmt*>(&s)) {
            count_struct_temps_expr(*ms->subject, total);
            for (auto& arm : ms->arms) {
                if (arm.guard) count_struct_temps_expr(*arm.guard, total);
                if (arm.pattern) count_struct_temps_expr(*arm.pattern, total);
                count_struct_temps_block(arm.body, total);
            }
            return;
        }
        if (auto* fs = ast_as<const ForStmt*>(&s)) {
            if (fs->init) count_struct_temps_stmt(*fs->init, total);
            if (fs->cond) count_struct_temps_expr(*fs->cond, total);
            if (fs->step) count_struct_temps_expr(*fs->step, total);
            count_struct_temps_block(fs->body, total); return;
        }
        if (auto* bs = ast_as<const BlockStmt*>(&s)) { count_struct_temps_block(bs->block, total); return; }
        if (auto* sw = ast_as<const SwitchStmt*>(&s)) {
            count_struct_temps_expr(*sw->subject, total);
            for (auto& c : sw->cases) count_struct_temps_block(c.body, total);
            return;
        }
        if (auto* tc = ast_as<const TryCatchStmt*>(&s)) {
            count_struct_temps_block(tc->try_body, total);
            for (const auto& cc : tc->catches) count_struct_temps_block(cc.body, total);
            return;
        }
        if (auto* th = ast_as<const ThrowStmt*>(&s)) { if (th->value) count_struct_temps_expr(*th->value, total); return; }
        if (auto* ys = ast_as<const YieldStmt*>(&s)) { if (ys->value) count_struct_temps_expr(*ys->value, total); return; }
    }
    void count_struct_temps_expr(const Expr& ex, int32_t& total) {
        safety::DepthGuard guard(lower_depth, MAX_COMPILE_DEPTH, "thin_lower::count_struct_temps_expr");
        if (auto* c = ast_as<const CallExpr*>(&ex)) {
            if (c->receiver) count_struct_temps_expr(*c->receiver, total);
            for (auto& a : c->args) {
                if (a->ty && is_by_value_aggregate(a->ty) &&
                    !ast_as<const Ident*>(a.get()))
                    total += value_bytes(a->ty, ctx.structs);
                count_struct_temps_expr(*a, total);
            }
            return;
        }
        if (auto* b = ast_as<const BinExpr*>(&ex)) { count_struct_temps_expr(*b->lhs, total); count_struct_temps_expr(*b->rhs, total); return; }
        if (auto* u = ast_as<const UnaryExpr*>(&ex)) { count_struct_temps_expr(*u->operand, total); return; }
        if (auto* c = ast_as<const CastExpr*>(&ex)) { count_struct_temps_expr(*c->operand, total); return; }
        if (auto* t = ast_as<const TernaryExpr*>(&ex)) { count_struct_temps_expr(*t->cond, total); count_struct_temps_expr(*t->then_e, total); count_struct_temps_expr(*t->else_e, total); return; }
        if (auto* a = ast_as<const AssignExpr*>(&ex)) { if (a->target) count_struct_temps_expr(*a->target, total); count_struct_temps_expr(*a->value, total); return; }
        if (auto* ix = ast_as<const IndexExpr*>(&ex)) { count_struct_temps_expr(*ix->base, total); count_struct_temps_expr(*ix->index, total); return; }
        if (auto* fx = ast_as<const FieldExpr*>(&ex)) { count_struct_temps_expr(*fx->base, total); return; }
        if (auto* v = ast_as<const ViewExpr*>(&ex)) { count_struct_temps_expr(*v->base, total); if (v->lo) count_struct_temps_expr(*v->lo, total); if (v->hi) count_struct_temps_expr(*v->hi, total); return; }
        if (auto* sl = ast_as<const StructLit*>(&ex)) { for (auto& kv : sl->fields) count_struct_temps_expr(*kv.second, total); return; }
        if (auto* ne = ast_as<const NewExpr*>(&ex)) {
            total += 8;  // 8-byte rooted GC slot for the newly allocated object
            for (auto& kv : ne->fields) if (kv.second) count_struct_temps_expr(*kv.second, total);
            for (auto& a : ne->args) if (a) count_struct_temps_expr(*a, total);
            return;
        }
        if (auto* d = ast_as<const DerefExpr*>(&ex)) {
            if (d->operand) count_struct_temps_expr(*d->operand, total);
            return;
        }
        // #20: a LambdaExpr allocs a __envtmp$N frame temp of env_size bytes
        // (rounded up to 8). Count it so the frame is sized to hold the env.
        // GC path (use_gc_env): the env itself lives on the GC heap; the frame
        // only needs an 8-byte slot to hold the env_ptr returned by
        // __ember_gc_alloc_env, so count 8 (not env_size). Mirrors CG
        // (codegen.cpp:1110-1117).
        if (auto* le = ast_as<const LambdaExpr*>(&ex)) {
            if (le->env_size > 0)
                total += ctx.use_gc_env ? 8 : int32_t((le->env_size + 7) & ~7);
            return;
        }
    }

    void count_arr_temps_block(const Block& b, int32_t& total) {
        safety::DepthGuard guard(lower_depth, MAX_COMPILE_DEPTH, "thin_lower::count_arr_temps_block");
        for (auto& s : b.stmts) count_arr_temps_stmt(*s, total);
    }
    void count_arr_temps_stmt(const Stmt& s, int32_t& total) {
        safety::DepthGuard guard(lower_depth, MAX_COMPILE_DEPTH, "thin_lower::count_arr_temps_stmt");
        if (ast_as<const StaticAssertStmt*>(&s)) return;
        if (auto* ls = ast_as<const LetStmt*>(&s)) { if (ls->init) count_arr_temps_expr(*ls->init, total); return; }
        if (auto* es = ast_as<const ExprStmt*>(&s)) { count_arr_temps_expr(*es->expr, total); return; }
        if (auto* rs = ast_as<const ReturnStmt*>(&s)) { if (rs->value) count_arr_temps_expr(*rs->value, total); return; }
        if (auto* ds = ast_as<const DeferStmt*>(&s)) { count_arr_temps_expr(*ds->expr, total); return; }
        if (auto* dl = ast_as<const DeleteStmt*>(&s)) { if (dl->expr) count_arr_temps_expr(*dl->expr, total); return; }
        if (auto* is = ast_as<const IfStmt*>(&s)) {
            walk_if_chain(*is, [&](const Expr& e){ count_arr_temps_expr(e, total); }, [&](const Block& b){ count_arr_temps_block(b, total); });
            return;
        }
        if (auto* ws = ast_as<const WhileStmt*>(&s)) { count_arr_temps_expr(*ws->cond, total); count_arr_temps_block(ws->body, total); return; }
        if (auto* ds = ast_as<const DoWhileStmt*>(&s)) { count_arr_temps_block(ds->body, total); count_arr_temps_expr(*ds->cond, total); return; }
        if (auto* fe = ast_as<const ForEachStmt*>(&s)) { count_arr_temps_expr(*fe->iter, total); count_arr_temps_block(fe->body, total); return; }
        if (auto* ms = ast_as<const MatchStmt*>(&s)) {
            count_arr_temps_expr(*ms->subject, total);
            for (auto& arm : ms->arms) {
                if (arm.guard) count_arr_temps_expr(*arm.guard, total);
                if (arm.pattern) count_arr_temps_expr(*arm.pattern, total);
                count_arr_temps_block(arm.body, total);
            }
            return;
        }
        if (auto* fs = ast_as<const ForStmt*>(&s)) {
            if (fs->init) count_arr_temps_stmt(*fs->init, total);
            if (fs->cond) count_arr_temps_expr(*fs->cond, total);
            if (fs->step) count_arr_temps_expr(*fs->step, total);
            count_arr_temps_block(fs->body, total); return;
        }
        if (auto* bs = ast_as<const BlockStmt*>(&s)) { count_arr_temps_block(bs->block, total); return; }
        if (auto* sw = ast_as<const SwitchStmt*>(&s)) {
            count_arr_temps_expr(*sw->subject, total);
            for (auto& c : sw->cases) count_arr_temps_block(c.body, total);
            return;
        }
        if (auto* tc = ast_as<const TryCatchStmt*>(&s)) {
            count_arr_temps_block(tc->try_body, total);
            for (const auto& cc : tc->catches) count_arr_temps_block(cc.body, total);
            return;
        }
        if (auto* th = ast_as<const ThrowStmt*>(&s)) { if (th->value) count_arr_temps_expr(*th->value, total); return; }
        if (auto* ys = ast_as<const YieldStmt*>(&s)) { if (ys->value) count_arr_temps_expr(*ys->value, total); return; }
    }
    void count_arr_temps_expr(const Expr& ex, int32_t& total) {
        safety::DepthGuard guard(lower_depth, MAX_COMPILE_DEPTH, "thin_lower::count_arr_temps_expr");
        if (auto* al = ast_as<const ArrayLit*>(&ex)) {
            if (al->ty && al->ty->is_slice && al->ty->elem) {
                total += int32_t(al->elements.size()) * value_bytes(al->ty->elem.get(), ctx.structs);
            }
            for (auto& el : al->elements) count_arr_temps_expr(*el, total);
            return;
        }
        if (auto* c = ast_as<const CallExpr*>(&ex)) {
            if (c->receiver) count_arr_temps_expr(*c->receiver, total);
            for (auto& a : c->args) count_arr_temps_expr(*a, total);
            return;
        }
        if (auto* b = ast_as<const BinExpr*>(&ex)) { count_arr_temps_expr(*b->lhs, total); count_arr_temps_expr(*b->rhs, total); return; }
        if (auto* u = ast_as<const UnaryExpr*>(&ex)) { count_arr_temps_expr(*u->operand, total); return; }
        if (auto* c = ast_as<const CastExpr*>(&ex)) { count_arr_temps_expr(*c->operand, total); return; }
        if (auto* t = ast_as<const TernaryExpr*>(&ex)) { count_arr_temps_expr(*t->cond, total); count_arr_temps_expr(*t->then_e, total); count_arr_temps_expr(*t->else_e, total); return; }
        if (auto* a = ast_as<const AssignExpr*>(&ex)) { if (a->target) count_arr_temps_expr(*a->target, total); count_arr_temps_expr(*a->value, total); return; }
        if (auto* ix = ast_as<const IndexExpr*>(&ex)) { count_arr_temps_expr(*ix->base, total); count_arr_temps_expr(*ix->index, total); return; }
        if (auto* fx = ast_as<const FieldExpr*>(&ex)) { count_arr_temps_expr(*fx->base, total); return; }
        if (auto* v = ast_as<const ViewExpr*>(&ex)) { count_arr_temps_expr(*v->base, total); if (v->lo) count_arr_temps_expr(*v->lo, total); if (v->hi) count_arr_temps_expr(*v->hi, total); return; }
        if (auto* sl = ast_as<const StructLit*>(&ex)) { for (auto& kv : sl->fields) count_arr_temps_expr(*kv.second, total); return; }
    }

    void count_str_temps_block(const Block& b, int32_t& total) {
        safety::DepthGuard guard(lower_depth, MAX_COMPILE_DEPTH, "thin_lower::count_str_temps_block");
        for (auto& s : b.stmts) count_str_temps_stmt(*s, total);
    }
    void count_str_temps_stmt(const Stmt& s, int32_t& total) {
        safety::DepthGuard guard(lower_depth, MAX_COMPILE_DEPTH, "thin_lower::count_str_temps_stmt");
        if (ast_as<const StaticAssertStmt*>(&s)) return;
        if (auto* ls = ast_as<const LetStmt*>(&s)) { if (ls->init) count_str_temps_expr(*ls->init, total); return; }
        if (auto* es = ast_as<const ExprStmt*>(&s)) { count_str_temps_expr(*es->expr, total); return; }
        if (auto* rs = ast_as<const ReturnStmt*>(&s)) { if (rs->value) count_str_temps_expr(*rs->value, total); return; }
        if (auto* ds = ast_as<const DeferStmt*>(&s)) { count_str_temps_expr(*ds->expr, total); return; }
        if (auto* is = ast_as<const IfStmt*>(&s)) {
            walk_if_chain(*is, [&](const Expr& e){ count_str_temps_expr(e, total); }, [&](const Block& b){ count_str_temps_block(b, total); });
            return;
        }
        if (auto* ws = ast_as<const WhileStmt*>(&s)) { count_str_temps_expr(*ws->cond, total); count_str_temps_block(ws->body, total); return; }
        if (auto* ds = ast_as<const DoWhileStmt*>(&s)) { count_str_temps_block(ds->body, total); count_str_temps_expr(*ds->cond, total); return; }
        if (auto* fe = ast_as<const ForEachStmt*>(&s)) { count_str_temps_expr(*fe->iter, total); count_str_temps_block(fe->body, total); return; }
        if (auto* ms = ast_as<const MatchStmt*>(&s)) {
            count_str_temps_expr(*ms->subject, total);
            for (auto& arm : ms->arms) {
                if (arm.guard) count_str_temps_expr(*arm.guard, total);
                if (arm.pattern) count_str_temps_expr(*arm.pattern, total);
                count_str_temps_block(arm.body, total);
            }
            return;
        }
        if (auto* fs = ast_as<const ForStmt*>(&s)) {
            if (fs->init) count_str_temps_stmt(*fs->init, total);
            if (fs->cond) count_str_temps_expr(*fs->cond, total);
            if (fs->step) count_str_temps_expr(*fs->step, total);
            count_str_temps_block(fs->body, total); return;
        }
        if (auto* bs = ast_as<const BlockStmt*>(&s)) { count_str_temps_block(bs->block, total); return; }
        if (auto* sw = ast_as<const SwitchStmt*>(&s)) {
            count_str_temps_expr(*sw->subject, total);
            for (auto& c : sw->cases) count_str_temps_block(c.body, total);
            return;
        }
        if (auto* tc = ast_as<const TryCatchStmt*>(&s)) {
            count_str_temps_block(tc->try_body, total);
            for (const auto& cc : tc->catches) count_str_temps_block(cc.body, total);
            return;
        }
        if (auto* th = ast_as<const ThrowStmt*>(&s)) { if (th->value) count_str_temps_expr(*th->value, total); return; }
        if (auto* ys = ast_as<const YieldStmt*>(&s)) { if (ys->value) count_str_temps_expr(*ys->value, total); return; }
    }
    void count_str_temps_expr(const Expr& ex, int32_t& total) {
        safety::DepthGuard guard(lower_depth, MAX_COMPILE_DEPTH, "thin_lower::count_str_temps_expr");
        if (auto* lit = ast_as<const StringLit*>(&ex)) {
            // The StringLit lowering (lower_expr's StringLit case) ALWAYS
            // allocates a 16-byte {ptr,len} slice frame slot (encrypted or
            // not — the slice must be frame-backed because the ConstInt(len)
            // that follows clobbers rax where ptr lives). An encrypted literal
            // additionally allocates baked_len bytes for the decrypted-data
            // buffer (alloc_str_temp). An implicit-to-string literal
            // additionally allocates an 8-byte handle slot for the CallNative
            // result (frame-backed across the next DepthCheck). The frame-size
            // pre-count MUST account for all three or the lowerer writes past
            // frame_size (the validator's frame_off-span check then rejects
            // the lowered IR — the marker-baseline failure).
            total += 16;  // slice {ptr,len} slot (always)
            if (lit->encrypted && lit->baked_key != 0 && lit->baked_len > 0)
                total += int32_t(lit->baked_len);  // decrypted-data buffer
            if (lit->implicit_to_string && lit->to_string_native_fn)
                total += 8;  // string-handle CallNative result slot
            return;
        }
        if (auto* c = ast_as<const CallExpr*>(&ex)) {
            if (c->receiver) count_str_temps_expr(*c->receiver, total);
            for (auto& a : c->args) count_str_temps_expr(*a, total);
            return;
        }
        if (auto* b = ast_as<const BinExpr*>(&ex)) { count_str_temps_expr(*b->lhs, total); count_str_temps_expr(*b->rhs, total); return; }
        if (auto* u = ast_as<const UnaryExpr*>(&ex)) { count_str_temps_expr(*u->operand, total); return; }
        if (auto* c = ast_as<const CastExpr*>(&ex)) { count_str_temps_expr(*c->operand, total); return; }
        if (auto* t = ast_as<const TernaryExpr*>(&ex)) { count_str_temps_expr(*t->cond, total); count_str_temps_expr(*t->then_e, total); count_str_temps_expr(*t->else_e, total); return; }
        if (auto* a = ast_as<const AssignExpr*>(&ex)) { if (a->target) count_str_temps_expr(*a->target, total); count_str_temps_expr(*a->value, total); return; }
        if (auto* ix = ast_as<const IndexExpr*>(&ex)) { count_str_temps_expr(*ix->base, total); count_str_temps_expr(*ix->index, total); return; }
        if (auto* fx = ast_as<const FieldExpr*>(&ex)) { count_str_temps_expr(*fx->base, total); return; }
        if (auto* v = ast_as<const ViewExpr*>(&ex)) { count_str_temps_expr(*v->base, total); if (v->lo) count_str_temps_expr(*v->lo, total); if (v->hi) count_str_temps_expr(*v->hi, total); return; }
        if (auto* sl = ast_as<const StructLit*>(&ex)) { for (auto& kv : sl->fields) count_str_temps_expr(*kv.second, total); return; }
        if (auto* al = ast_as<const ArrayLit*>(&ex)) { for (auto& el : al->elements) count_str_temps_expr(*el, total); return; }
    }

    // Count short-circuit (&&/||) result temps: one 8-byte bool frame slot per
    // LAnd/LOr BinExpr (the IR lowering's join-block result vreg must be frame-
    // backed; see the logical-temp note in the frame-plan computation). Recurses
    // into every expr/stmt shape that can contain a BinExpr (the same shapes the
    // other count_*_temps walkers cover).
    void count_logical_temps_block(const Block& b, int32_t& total) {
        safety::DepthGuard guard(lower_depth, MAX_COMPILE_DEPTH, "thin_lower::count_logical_temps_block");
        for (auto& s : b.stmts) count_logical_temps_stmt(*s, total);
    }
    void count_logical_temps_stmt(const Stmt& s, int32_t& total) {
        safety::DepthGuard guard(lower_depth, MAX_COMPILE_DEPTH, "thin_lower::count_logical_temps_stmt");
        if (ast_as<const StaticAssertStmt*>(&s)) return;
        if (auto* ls = ast_as<const LetStmt*>(&s)) { if (ls->init) count_logical_temps_expr(*ls->init, total); return; }
        if (auto* es = ast_as<const ExprStmt*>(&s)) { count_logical_temps_expr(*es->expr, total); return; }
        if (auto* rs = ast_as<const ReturnStmt*>(&s)) { if (rs->value) count_logical_temps_expr(*rs->value, total); return; }
        if (auto* ds = ast_as<const DeferStmt*>(&s)) { count_logical_temps_expr(*ds->expr, total); return; }
        if (auto* is = ast_as<const IfStmt*>(&s)) {
            walk_if_chain(*is, [&](const Expr& e){ count_logical_temps_expr(e, total); }, [&](const Block& b){ count_logical_temps_block(b, total); });
            return;
        }
        if (auto* ws = ast_as<const WhileStmt*>(&s)) { count_logical_temps_expr(*ws->cond, total); count_logical_temps_block(ws->body, total); return; }
        if (auto* ds = ast_as<const DoWhileStmt*>(&s)) { count_logical_temps_block(ds->body, total); count_logical_temps_expr(*ds->cond, total); return; }
        if (auto* fe = ast_as<const ForEachStmt*>(&s)) { count_logical_temps_expr(*fe->iter, total); count_logical_temps_block(fe->body, total); return; }
        if (auto* ms = ast_as<const MatchStmt*>(&s)) {
            count_logical_temps_expr(*ms->subject, total);
            for (auto& arm : ms->arms) {
                if (arm.guard) count_logical_temps_expr(*arm.guard, total);
                if (arm.pattern) count_logical_temps_expr(*arm.pattern, total);
                count_logical_temps_block(arm.body, total);
            }
            return;
        }
        if (auto* fs = ast_as<const ForStmt*>(&s)) {
            if (fs->init) count_logical_temps_stmt(*fs->init, total);
            if (fs->cond) count_logical_temps_expr(*fs->cond, total);
            if (fs->step) count_logical_temps_expr(*fs->step, total);
            count_logical_temps_block(fs->body, total); return;
        }
        if (auto* bs = ast_as<const BlockStmt*>(&s)) { count_logical_temps_block(bs->block, total); return; }
        if (auto* sw = ast_as<const SwitchStmt*>(&s)) {
            count_logical_temps_expr(*sw->subject, total);
            for (auto& c : sw->cases) count_logical_temps_block(c.body, total);
            return;
        }
        if (auto* tc = ast_as<const TryCatchStmt*>(&s)) {
            count_logical_temps_block(tc->try_body, total);
            for (const auto& cc : tc->catches) count_logical_temps_block(cc.body, total);
            return;
        }
        if (auto* th = ast_as<const ThrowStmt*>(&s)) { if (th->value) count_logical_temps_expr(*th->value, total); return; }
        if (auto* ys = ast_as<const YieldStmt*>(&s)) { if (ys->value) count_logical_temps_expr(*ys->value, total); return; }
    }
    void count_logical_temps_expr(const Expr& ex, int32_t& total) {
        safety::DepthGuard guard(lower_depth, MAX_COMPILE_DEPTH, "thin_lower::count_logical_temps_expr");
        if (auto* b = ast_as<const BinExpr*>(&ex)) {
            if (b->op == BinExpr::Op::LAnd || b->op == BinExpr::Op::LOr) total += 8;
            count_logical_temps_expr(*b->lhs, total); count_logical_temps_expr(*b->rhs, total); return;
        }
        if (auto* c = ast_as<const CallExpr*>(&ex)) {
            if (c->receiver) count_logical_temps_expr(*c->receiver, total);
            for (auto& a : c->args) count_logical_temps_expr(*a, total);
            return;
        }
        if (auto* u = ast_as<const UnaryExpr*>(&ex)) { count_logical_temps_expr(*u->operand, total); return; }
        if (auto* c = ast_as<const CastExpr*>(&ex)) { count_logical_temps_expr(*c->operand, total); return; }
        if (auto* t = ast_as<const TernaryExpr*>(&ex)) { count_logical_temps_expr(*t->cond, total); count_logical_temps_expr(*t->then_e, total); count_logical_temps_expr(*t->else_e, total); return; }
        if (auto* a = ast_as<const AssignExpr*>(&ex)) { if (a->target) count_logical_temps_expr(*a->target, total); count_logical_temps_expr(*a->value, total); return; }
        if (auto* ix = ast_as<const IndexExpr*>(&ex)) { count_logical_temps_expr(*ix->base, total); count_logical_temps_expr(*ix->index, total); return; }
        if (auto* fx = ast_as<const FieldExpr*>(&ex)) { count_logical_temps_expr(*fx->base, total); return; }
        if (auto* v = ast_as<const ViewExpr*>(&ex)) { count_logical_temps_expr(*v->base, total); if (v->lo) count_logical_temps_expr(*v->lo, total); if (v->hi) count_logical_temps_expr(*v->hi, total); return; }
        if (auto* sl = ast_as<const StructLit*>(&ex)) { for (auto& kv : sl->fields) count_logical_temps_expr(*kv.second, total); return; }
        if (auto* al = ast_as<const ArrayLit*>(&ex)) { for (auto& el : al->elements) count_logical_temps_expr(*el, total); return; }
    }

    void collect_defers(const Block& b) {
        for (auto& s : b.stmts) {
            if (auto* ds = ast_as<const DeferStmt*>(s.get())) {
                size_t index = defer_sites.size();
                defer_sites.push_back(DeferSite{ds});
                defer_site_indices[ds] = index;
            }
            if (auto* is = ast_as<const IfStmt*>(s.get()))
                walk_if_chain(*is, [](const Expr&){}, [&](const Block& b){ collect_defers(b); });
            if (auto* ws = ast_as<const WhileStmt*>(s.get())) collect_defers(ws->body);
            if (auto* ds = ast_as<const DoWhileStmt*>(s.get())) collect_defers(ds->body);
            if (auto* fe = ast_as<const ForEachStmt*>(s.get())) collect_defers(fe->body);
            if (auto* bs = ast_as<const BlockStmt*>(s.get())) collect_defers(bs->block);
            if (auto* fs = ast_as<const ForStmt*>(s.get())) collect_defers(fs->body);
            if (auto* sw = ast_as<const SwitchStmt*>(s.get())) for (auto& c : sw->cases) collect_defers(c.body);
            if (auto* ms = ast_as<const MatchStmt*>(s.get())) for (auto& arm : ms->arms) collect_defers(arm.body);
            if (auto* tc = ast_as<const TryCatchStmt*>(s.get())) { collect_defers(tc->try_body); for (const auto& cc : tc->catches) collect_defers(cc.body); }
        }
    }

    // ─────────────── budget cost (mechanical copy of CG::block_cost) ───────────────
    static int64_t cost_add(int64_t a, int64_t b) {
        const int64_t cap = std::numeric_limits<int32_t>::max();
        return a >= cap - b ? cap : a + b;
    }
    static int64_t aggregate_copy_cost(const Type* t, const StructLayoutTable* structs) {
        if (!t) return 1;
        if (t->is_slice) return 2;
        int32_t bytes = value_bytes(t, structs);
        int64_t n = (int64_t(bytes) + 7) / 8;
        return n < 1 ? 1 : n;
    }
    int64_t block_cost(const Block& b) {
        safety::DepthGuard guard(lower_depth, MAX_COMPILE_DEPTH, "thin_lower::block_cost");
        int64_t n = 0;
        for (auto& s : b.stmts) n = cost_add(n, cost_add(1, stmt_cost(*s)));
        return n < 1 ? 1 : n;
    }
    // R2 (F109 class): K3 lowers every by-value struct / fixed-array value with
    // a full-size CopyBytes (a global read copies into a temp, an assignment
    // copies into the target, a ternary into its join temp, an element read
    // into a temp). Charge every aggregate-typed expression node its copy size
    // (1 unit per 8 bytes) on top of the node cost, so a loop moving 120 KB per
    // iteration is not charged a couple of units. The one exception (GA-PERF-07)
    // is the base of an index, a field access or a view when it is a place:
    // it is addressed, not copied (see base_cost).
    int64_t expr_cost(const Expr& ex) {
        int64_t n = expr_cost_node(ex);
        if (is_by_value_aggregate(ex.ty)) n = cost_add(n, aggregate_copy_cost(ex.ty, ctx.structs));
        return n;
    }
    // GA-PERF-07: the base of an index, a field access or a view is only
    // addressed, not copied, when it is a place (a chain of Ident, DerefExpr,
    // FieldExpr and IndexExpr), so it is charged for its own nodes alone. A
    // base that is a call, a ternary, a literal or a cast is materialised into
    // a temp and is still charged as a copy. An Ident that names a lambda
    // capture is copied out of the environment at each use: also a copy.
    // codegen.cpp CG::base_cost is the mirror; keep the two identical.
    bool is_place_base(const Expr& b) const {
        if (auto* id = ast_as<const Ident*>(&b))
            return !(compiling_lambda && lambda_captures.count(id->name));
        return ast_as<const DerefExpr*>(&b) || ast_as<const FieldExpr*>(&b) ||
               ast_as<const IndexExpr*>(&b);
    }
    int64_t base_cost(const Expr& b) {
        return is_place_base(b) ? expr_cost_node(b) : expr_cost(b);
    }
    int64_t expr_cost_node(const Expr& ex) {
        safety::DepthGuard guard(lower_depth, MAX_COMPILE_DEPTH, "thin_lower::expr_cost");
        if (ast_as<const IntLit*>(&ex))     return 1;
        if (ast_as<const FloatLit*>(&ex))   return 1;
        if (ast_as<const BoolLit*>(&ex))    return 1;
        // R2 / R16: a literal is copied (decrypted) into a frame buffer per use.
        if (auto* sl = ast_as<const StringLit*>(&ex))
            return cost_add(1, sl->baked_len > 0 ? sl->baked_len / 8 : 0);
        if (ast_as<const Ident*>(&ex))      return 1;
        if (ast_as<const FnHandleExpr*>(&ex)) return 1;
        if (ast_as<const SizeofExpr*>(&ex)) return 1;
        if (ast_as<const OffsetofExpr*>(&ex)) return 1;
        if (ast_as<const EnumAccessExpr*>(&ex)) return 1;
        if (auto* b = ast_as<const BinExpr*>(&ex)) {
            int64_t n = 1;
            n = cost_add(n, expr_cost(*b->lhs));
            n = cost_add(n, expr_cost(*b->rhs));
            if (b->is_overload) n = cost_add(n, 2);
            return n;
        }
        if (auto* u = ast_as<const UnaryExpr*>(&ex)) return cost_add(1, expr_cost(*u->operand));
        if (auto* c = ast_as<const CastExpr*>(&ex))  return cost_add(1, expr_cost(*c->operand));
        if (auto* t = ast_as<const TernaryExpr*>(&ex)) return cost_add(cost_add(cost_add(1, expr_cost(*t->cond)), expr_cost(*t->then_e)), expr_cost(*t->else_e));
        if (auto* a = ast_as<const AssignExpr*>(&ex)) {
            int64_t n = cost_add(1, expr_cost(*a->value));
            if (a->target) n = cost_add(n, expr_cost(*a->target));
            return n;
        }
        if (auto* ix = ast_as<const IndexExpr*>(&ex)) return cost_add(cost_add(1, base_cost(*ix->base)), expr_cost(*ix->index));
        if (auto* fx = ast_as<const FieldExpr*>(&ex)) return cost_add(1, base_cost(*fx->base));
        if (auto* v = ast_as<const ViewExpr*>(&ex))   return cost_add(cost_add(cost_add(1, base_cost(*v->base)), v->lo ? expr_cost(*v->lo) : 0), v->hi ? expr_cost(*v->hi) : 0);
        if (auto* sl = ast_as<const StructLit*>(&ex)) {
            int64_t n = 1;
            for (auto& kv : sl->fields) n = cost_add(n, expr_cost(*kv.second));
            return n;
        }
        if (auto* al = ast_as<const ArrayLit*>(&ex)) {
            int64_t n = 1;
            for (auto& el : al->elements) n = cost_add(n, expr_cost(*el));
            return n;
        }
        if (auto* c = ast_as<const CallExpr*>(&ex)) {
            int64_t n = 2;
            if (c->receiver) n = cost_add(n, expr_cost(*c->receiver));
            for (auto& a : c->args) {
                n = cost_add(n, expr_cost(*a));
                n = cost_add(n, 1);
                if (a) n = cost_add(n, aggregate_copy_cost(a->ty, ctx.structs));
            }
            if (c->indirect_target) n = cost_add(n, expr_cost(*c->indirect_target));
            if (c->lambda_target) n = cost_add(n, expr_cost(*c->lambda_target));   // as codegen.cpp's call cost does: both back ends charge the same
            return n;
        }
        return 1;
    }
    // An if statement costs 1 + cond + then + else. For an else-if link the
    // else block is block_cost({next arm}) = max(1, cost_add(1, cost(next))),
    // so fold the chain from its last arm outwards instead of recursing
    // through block_cost/stmt_cost once per arm (same value, O(1) depth).
    int64_t if_chain_cost(const IfStmt& first) {
        std::vector<const IfStmt*> arms;
        for (const IfStmt* is = &first; is; is = else_if_next(*is)) arms.push_back(is);
        auto arm_cost = [&](const IfStmt& is, int64_t else_cost) {
            return cost_add(cost_add(1, is.cond ? expr_cost(*is.cond) : 0),
                            cost_add(block_cost(is.then_b), else_cost));
        };
        const IfStmt& last = *arms.back();
        int64_t n = arm_cost(last, last.has_else ? block_cost(last.else_b) : 0);
        for (size_t i = arms.size() - 1; i-- > 0; ) {
            int64_t link = cost_add(0, cost_add(1, n));  // block_cost of {next arm}
            n = arm_cost(*arms[i], link < 1 ? 1 : link);
        }
        return n;
    }
    int64_t stmt_cost(const Stmt& s) {
        safety::DepthGuard guard(lower_depth, MAX_COMPILE_DEPTH, "thin_lower::stmt_cost");
        // static_assert produces no code, so it costs zero.
        if (ast_as<const StaticAssertStmt*>(&s)) return 0;
        if (auto* bs = ast_as<const BlockStmt*>(&s))  return block_cost(bs->block);
        if (auto* is = ast_as<const IfStmt*>(&s)) return if_chain_cost(*is);
        if (auto* ws = ast_as<const WhileStmt*>(&s))
            return cost_add(cost_add(1, ws->cond ? expr_cost(*ws->cond) : 0), block_cost(ws->body));
        if (auto* fs = ast_as<const ForStmt*>(&s)) {
            int64_t n = cost_add(1, block_cost(fs->body));
            if (fs->cond) n = cost_add(n, expr_cost(*fs->cond));
            if (fs->step)  n = cost_add(n, expr_cost(*fs->step));
            if (fs->init)  n = cost_add(n, stmt_cost(*fs->init));
            return n;
        }
        if (auto* ds = ast_as<const DoWhileStmt*>(&s))
            return cost_add(cost_add(1, ds->cond ? expr_cost(*ds->cond) : 0), block_cost(ds->body));
        if (auto* fe = ast_as<const ForEachStmt*>(&s))
            return cost_add(cost_add(cost_add(1, fe->iter ? expr_cost(*fe->iter) : 0), 1),
                            cost_add(block_cost(fe->body), foreach_elem_cost(*fe)));
        if (auto* sw = ast_as<const SwitchStmt*>(&s)) {
            int64_t n = sw->subject ? expr_cost(*sw->subject) : 0;
            n = cost_add(n, int64_t(sw->cases.size()));
            for (auto& c : sw->cases) n = cost_add(n, block_cost(c.body));
            return n;
        }
        if (auto* ms = ast_as<const MatchStmt*>(&s)) {
            int64_t n = ms->subject ? expr_cost(*ms->subject) : 0;
            n = cost_add(n, int64_t(ms->arms.size()));  // compare chain
            for (auto& arm : ms->arms) {
                if (arm.guard) n = cost_add(n, expr_cost(*arm.guard));
                if (arm.pattern) n = cost_add(n, expr_cost(*arm.pattern));
                n = cost_add(n, block_cost(arm.body));
            }
            return n;
        }
        if (auto* ls = ast_as<const LetStmt*>(&s)) {
            if (ls->init) return cost_add(1, expr_cost(*ls->init));
            // R2: an uninitialized by-value aggregate is zero-filled in full.
            const Type* lt = ls->ty.get();
            return is_by_value_aggregate(lt) ? cost_add(1, aggregate_copy_cost(lt, ctx.structs)) : 1;
        }
        if (auto* rs = ast_as<const ReturnStmt*>(&s)) return rs->value ? cost_add(1, expr_cost(*rs->value)) : 1;
        if (auto* es = ast_as<const ExprStmt*>(&s))   return cost_add(1, expr_cost(*es->expr));
        if (auto* ds = ast_as<const DeferStmt*>(&s))  return ds->expr ? cost_add(1, expr_cost(*ds->expr)) : 1;
        // F77: try/catch, throw and yield mirror CG::stmt_cost exactly. Before
        // this they fell to `return 1`, so a loop body wrapped in a try block
        // was charged ~2 units per iteration however much it executed.
        if (auto* tc = ast_as<const TryCatchStmt*>(&s)) {
            int64_t cost = cost_add(20, block_cost(tc->try_body));
            for (const auto& cc : tc->catches) cost = cost_add(cost, block_cost(cc.body));
            return cost;
        }
        if (auto* th = ast_as<const ThrowStmt*>(&s))
            return cost_add(15, th->value ? expr_cost(*th->value) : 0);
        if (auto* ys = ast_as<const YieldStmt*>(&s))
            return cost_add(6, ys->value ? expr_cost(*ys->value) : 0);
        return 1;  // Break/Continue and other leaf statements
    }
    // F109: the cost charged on a loop's back-edge. The condition (plus its
    // compare/branch) and a `for` step run on EVERY iteration, so they are
    // charged at the latch with the body; previously only block_cost(body)
    // was, which made a large condition/step expression nearly free per
    // iteration (the entry charge counts their first evaluation only).
    // R2: a slice for-each copies one element into the loop variable per
    // iteration (a full CopyBytes for a struct / fixed-array element).
    int64_t foreach_elem_cost(const ForEachStmt& fe) {
        if (fe.array_elem_ty) return 1;
        const Type* it = fe.iter ? fe.iter->ty : nullptr;
        const Type* et = (it && it->elem) ? it->elem.get() : nullptr;
        return is_by_value_aggregate(et) ? cost_add(1, aggregate_copy_cost(et, ctx.structs)) : 1;
    }
    int64_t loop_latch_cost(const Block& body, const Expr* cond, const Expr* step) {
        int64_t n = block_cost(body);
        if (cond) n = cost_add(n, cost_add(1, expr_cost(*cond)));
        if (step) n = cost_add(n, expr_cost(*step));
        return n;
    }

    // ─────────────── globals resolution (mirrors CG) ───────────────
    const std::unordered_map<std::string, uint32_t>* gidx() const {
        return ctx.globals_index ? ctx.globals_index : (g_globals_for_codegen ? &g_globals_for_codegen->index : nullptr);
    }
    const std::unordered_map<std::string, uint32_t>* goffsets() const {
        return ctx.globals_offsets ? ctx.globals_offsets : (g_globals_for_codegen ? &g_globals_for_codegen->offsets : nullptr);
    }
    const std::unordered_map<std::string, const Type*>* gtypes() const {
        return ctx.globals_types ? ctx.globals_types : (g_globals_for_codegen ? &g_globals_for_codegen->types : nullptr);
    }
    // A global whose value fits one 8-byte word: the only kind the legacy
    // `index*8` layout can hold (not a slice/lambda pair, fixed array or
    // registered by-value struct; opaque handles like `string` are words).
    bool is_word_sized_global_type(const Type* t) const {
        return t && !t->is_slice && !t->is_lambda && t->array_len == 0 &&
               !is_registered_struct_ty(t) && !t->is_void() &&
               value_bytes(t, ctx.structs) <= 8;
    }
    bool resolve_global(const std::string& name, int32_t& off, const Type*& ty) {
        const auto* idx = gidx();
        const auto* offs = goffsets();
        const auto* tys = gtypes();
        if (!idx || !tys) return false;
        off = 0; bool found = false;
        auto tit = tys->find(name);
        ty = (tit != tys->end()) ? tit->second : nullptr;
        if (offs) { auto oit = offs->find(name); if (oit != offs->end()) { off = int32_t(oit->second); found = true; } }
        if (!found) {
            auto gi = idx->find(name);
            if (gi != idx->end()) {
                // F57 / K6: the `index*8` fallback (a host that sized the block
                // as count*8 and wired no typed offsets) is only sound for a
                // one-word global. An aggregate/slice/lambda global laid out
                // that way overlaps its neighbours and, when it is last, runs
                // past the host block (bounds checks use the DECLARED length),
                // so refuse to compile it instead of guessing.
                if (!is_word_sized_global_type(ty)) {
                    fail("global '" + name + "' is an aggregate/slice/lambda but the host "
                         "wired no typed globals_offsets (no index*8 fallback for it)");
                    return false;
                }
                off = int32_t(gi->second) * 8; found = true;
            }
        }
        if (!found) return false;
        return true;
    }

    // ─────────────── safety guards (mirror CG's emit_*_check, gated on flags) ───────────────
    void emit_depth_check(Loc loc) {
        if (!ctx.emit_depth_checks) return;
        ThinInstr& in = emit(ThinOp::DepthCheck, 0, 0, 0, loc);
        in.meta.trap_reason = uint8_t(TrapReason::StackOverflow);
    }
    void emit_budget_check(int64_t body_cost, Loc loc) {
        if (!ctx.emit_budget_checks || body_cost <= 0) return;
        ThinInstr& in = emit(ThinOp::BudgetCheck, 0, 0, 0, loc);
        in.imm.i = body_cost;
        in.meta.trap_reason = uint8_t(TrapReason::BudgetExceeded);
    }
    // R12 (F173): the guard carries the handle it validates in src1 (the
    // interpreter and emit_x64 read it from there; an operand-less guard
    // validated VReg 0 / whatever the scratch register held).
    //
    // TC91 / F179: with NO allowlist configured (fn_allowlist_base == 0 or
    // fn_slot_count <= 0) no CallTargetGuard op is lowered, so the indirect
    // call is emitted UNGUARDED by the lowering (fail-open): only whatever
    // dispatch-site check the backend adds itself remains (arm64 range-checks
    // against fn_slot_count when it is > 0; the WASM interpreter range- and
    // signature-checks every handle). Hosts compiling untrusted code must set
    // fn_allowlist_base / fn_slot_count (docs/spec/SAFETY_AND_SANDBOX.md §2);
    // safe_defaults() does not. The lowering cannot refuse the call instead:
    // the emit-em and bundle paths (raw code serialized for another process)
    // compile with no allowlist by design.
    void emit_call_target_guard(VReg handle, Loc loc) {
        if (ctx.fn_slot_count <= 0 || ctx.fn_allowlist_base == 0) return;
        ThinInstr& in = emit(ThinOp::CallTargetGuard, 0, handle, 0, loc);
        in.meta.trap_reason = uint8_t(TrapReason::BadCallTarget);
        in.meta.type = &type_i64(); in.meta.width = 8;
    }
    // BoundsCheck: src1 = idx vreg, src2 = len vreg (0 if imm len), imm.i = imm len (when src2==0).
    void emit_bounds_check(VReg idx, VReg len_vreg, int64_t imm_len, Loc loc, bool range = false,
                           VReg rlo = 0, VReg rhi = 0, VReg rlen = 0) {
        ThinInstr& in = emit(ThinOp::BoundsCheck, 0, idx, len_vreg, loc);
        in.meta.range_check = range ? 1 : 0;
        if (len_vreg == 0) in.imm.i = imm_len;
        if (range && ctx.debug_trap_locs && rlo && rhi && rlen) {
            in.args.push_back(rlo);
            in.args.push_back(rhi);
            in.args.push_back(rlen);
        }
        in.meta.trap_reason = uint8_t(TrapReason::BoundsCheck);
    }
    // DivOverflowCheck before signed Div/Mod: src1 = dividend, src2 = divisor
    // (0 for a literal divisor, whose value is imm.i). meta.type/width are the
    // operand type: the check is "dividend == MIN_w && divisor == -1" at that
    // width (D3). It is an early duplicate; the Div/Mod instruction itself is
    // the authoritative trap on every backend.
    void emit_div_overflow_check(VReg dividend, VReg divisor, int64_t imm_divisor,
                                 const Type* t, Loc loc) {
        ThinInstr& in = emit(ThinOp::DivOverflowCheck, 0, dividend, divisor, loc);
        if (divisor == 0) in.imm.i = imm_divisor;
        in.meta.trap_reason = uint8_t(TrapReason::DivOverflow);
        in.meta.type = t; in.meta.width = value_bytes(t, ctx.structs);
    }

    // D2 (--debug): IntOverflowCheck immediately before a user-site signed
    // + - * / unary minus. src2 == 0 means the rhs is the literal imm_rhs.
    // No-op unless ctx.checked_arith and `t` is a plain signed i8..i64.
    void emit_int_overflow_check(checked::Op op, VReg lhs, VReg rhs, int64_t imm_rhs,
                                 const Type* t, Loc loc) {
        if (!ctx.checked_arith || !t || !t->is_checked_signed()) return;
        ThinInstr& in = emit(ThinOp::IntOverflowCheck, 0, lhs, rhs, loc);
        if (rhs == 0) in.imm.i = imm_rhs;
        in.meta.cmp = uint8_t(op);
        in.meta.trap_reason = uint8_t(TrapReason::IntegerOverflow);
        in.meta.type = t; in.meta.width = value_bytes(t, ctx.structs);
    }

    // ─────────────── value materialization helpers ───────────────

    // Load a scalar/float local slot into a fresh vreg. For a slice, use load_slice_local.
    LoweredValue load_scalar_local(int32_t off, const Type* t, Loc loc) {
        if (t && (t->is_slice || t->is_lambda)) {
            // A lambda value is {slot, env_ptr} — same 2-vreg shape as a slice.
            VReg ptr = new_slice_vregs(t);
            ThinInstr& p = emit(ThinOp::LoadFrame, ptr, 0, 0, loc);
            p.meta.frame_off = off; p.meta.type = t; p.meta.width = 8;
            ThinInstr& l = emit(ThinOp::LoadFrame, ptr + 1, 0, 0, loc);
            l.meta.frame_off = off + 8; l.meta.type = &type_i64(); l.meta.width = 8;
            LoweredValue r{ LoweredValue::Slice, ptr, 0, t };
            r.homed = true;
            return r;
        }
        // K3 backstop: a struct / fixed array is never a register value. Every
        // aggregate consumer copies it with CopyBytes; reaching the scalar
        // 8-byte load here means a lowering path was missed — fail closed.
        if (is_by_value_aggregate(t)) {
            fail("aggregate value reached the scalar load path");
            return { LoweredValue::Scalar, 0, 0, t };
        }
        VReg v = new_vreg(t);
        ThinInstr& in = emit(ThinOp::LoadFrame, v, 0, 0, loc);
        in.meta.frame_off = off; in.meta.type = t;
        in.meta.width = value_bytes(t, ctx.structs);
        if (t && t->is_float()) in.meta.is_f32 = (t->prim == Prim::F32) ? 1 : 0;
        return { LoweredValue::Scalar, v, 0, t };
    }

    // Store a scalar/float/slice value (described by lv) into a local slot at off.
    void store_scalar_local(const LoweredValue& lv, int32_t off, Loc loc,
                            bool exact_width = false) {
        const Type* t = lv.ty;
        if (lv.vreg == 0 && lv.kind != LoweredValue::Aggregate) {
            fail("store of a value with no lowering (VReg 0)");
            return;
        }
        if (lv.kind == LoweredValue::Slice) {
            ThinInstr& p = emit(ThinOp::StoreFrame, 0, lv.vreg, 0, loc);
            p.meta.frame_off = off; p.meta.type = t; p.meta.width = 8;
            ThinInstr& l = emit(ThinOp::StoreFrame, 0, lv.vreg + 1, 0, loc);
            l.meta.frame_off = off + 8; l.meta.type = &type_i64(); l.meta.width = 8;
            return;
        }
        // K3 backstop: never move an aggregate through the scalar store path,
        // and never store the poison VReg 0 (stale register contents).
        if (lv.kind == LoweredValue::Aggregate || is_by_value_aggregate(t)) {
            fail("aggregate value reached the scalar store path");
            return;
        }
        ThinInstr& in = emit(ThinOp::StoreFrame, 0, lv.vreg, 0, loc);
        in.meta.frame_off = off; in.meta.type = t;
        in.meta.width = value_bytes(t, ctx.structs);
        // Scalar locals use eight-byte frame slots, but aggregate fields are
        // packed and must be written at their exact type width. field_off is
        // otherwise unused by StoreFrame and records that distinction.
        if (exact_width) in.meta.field_off = 1;
        if (t && t->is_float()) in.meta.is_f32 = (t->prim == Prim::F32) ? 1 : 0;
    }
    // Store a scalar/float value to a global slot at byte offset goff.
    void store_scalar_global(const LoweredValue& lv, int32_t goff, Loc loc) {
        const Type* t = lv.ty;
        if (lv.kind == LoweredValue::Aggregate || is_by_value_aggregate(t) || lv.vreg == 0) {
            fail("aggregate / unlowered value reached the scalar global store path");
            return;
        }
        ThinInstr& in = emit(ThinOp::StoreGlobal, 0, lv.vreg, 0, loc);
        in.meta.base_kind = AbsFixup::GlobalsBase;
        in.meta.addend = uint32_t(goff);
        in.meta.type = t;
        in.meta.width = value_bytes(t, ctx.structs);
        if (t && t->is_float()) in.meta.is_f32 = (t->prim == Prim::F32) ? 1 : 0;
    }

    // Materialize an aggregate value (StructLit/ArrayLit/aggregate Ident/call) into
    // a frame slot at `dst_off` (rbp-relative). Mirrors CG::store_value_to_memory.
    void store_value_to_frame(const Expr& value, const Type* t, int32_t dst_off, Loc loc);

    // CopyBytes from [rbp+src_off] to [rbp+dst_off], len bytes (both rbp-relative).
    void copy_frame_frame(int32_t dst_off, int32_t src_off, int32_t len, Loc loc) {
        ThinInstr& in = emit(ThinOp::CopyBytes, 0, 0, 0, loc);
        in.meta.frame_off = dst_off; in.meta.field_off = src_off; in.meta.len = len;
    }
    // CopyBytes from [globals_base+goff] to [rbp+dst_off], len bytes.
    void copy_global_frame(int32_t dst_off, int32_t goff, int32_t len, Loc loc) {
        ThinInstr& in = emit(ThinOp::CopyBytes, 0, 0, 0, loc);
        in.meta.base_kind = AbsFixup::GlobalsBase;  // src is global (dst vreg==0, src vreg==0 -> dst rbp)
        in.meta.frame_off = dst_off; in.meta.field_off = goff; in.meta.len = len;
    }
    // CopyBytes from [rbp+src_off] to [globals_base+goff], len bytes (temp -> global).
    // src1 is a sentinel (NOT a vreg): the emit decodes base_kind==GlobalsBase +
    // dst vreg==0 + src1!=0 as "the DEST is the global side" (copy_frame_global),
    // vs src1==0 "the SOURCE is the global side" (copy_global_frame). CopyBytes
    // never uses src1 as a real operand, so this is an unambiguous signal.
    void copy_frame_global(int32_t goff, int32_t src_off, int32_t len, Loc loc) {
        ThinInstr& in = emit(ThinOp::CopyBytes, 0, 1, 0, loc);
        in.meta.base_kind = AbsFixup::GlobalsBase;  // dst is global (src1=1 sentinel)
        in.meta.frame_off = goff; in.meta.field_off = src_off; in.meta.len = len;
    }
    // CopyBytes from [rbp+src_off] to [vreg-ptr+0], len bytes (return local struct through hidden ptr).
    void copy_frame_vptr(VReg dst_ptr, int32_t src_off, int32_t len, Loc loc) {
        ThinInstr& in = emit(ThinOp::CopyBytes, dst_ptr, 0, 0, loc);
        in.meta.frame_off = 0; in.meta.field_off = src_off; in.meta.len = len;
    }
    // CopyBytes from [globals_base+goff] to [vreg-ptr+0], len bytes.
    void copy_global_vptr(VReg dst_ptr, int32_t goff, int32_t len, Loc loc) {
        ThinInstr& in = emit(ThinOp::CopyBytes, dst_ptr, 0, 0, loc);
        in.meta.base_kind = AbsFixup::GlobalsBase;  // dst vreg != 0 -> src is global
        in.meta.frame_off = 0; in.meta.field_off = goff; in.meta.len = len;
    }
    // Zero `len` frame bytes at [rbp+off] with exact-width 8/4/2/1 stores
    // (never past the slot).
    void zero_frame_bytes(int32_t off, int32_t len, Loc loc) {
        VReg zero = new_vreg(&type_i64());
        ThinInstr& z = emit(ThinOp::ConstInt, zero, 0, 0, loc);
        z.imm.i = 0; z.meta.type = &type_i64(); z.meta.width = 8;
        for (int32_t k = 0; k < len; ) {
            const int32_t c = chunk_width(len - k);
            ThinInstr& st = emit(ThinOp::StoreFrame, 0, zero, 0, loc);
            st.meta.frame_off = off + k; st.meta.width = c;
            st.meta.type = chunk_type(c); st.meta.field_off = 1;  // exact width
            k += c;
        }
    }

    // resolve a local aggregate base (Ident or FieldExpr-of-Ident) to a frame offset + type
    bool local_value_offset(const Expr& ex, int32_t& off, const Type*& ty) const {
        if (auto* id = ast_as<const Ident*>(&ex)) {
            auto it = locals.find(id->name);
            if (it == locals.end()) return false;
            off = it->second;
            auto tt = local_types.find(id->name);
            ty = tt == local_types.end() ? ex.ty : tt->second;
            return true;
        }
        if (auto* fl = ast_as<const FieldExpr*>(&ex)) {
            const Type* base_ty = nullptr;
            if (!local_value_offset(*fl->base, off, base_ty) ||
                !is_struct_value_type(base_ty, ctx.structs)) return false;
            auto sit = ctx.structs->find(base_ty->struct_name);
            if (sit == ctx.structs->end()) return false;
            auto fit = sit->second.fields.find(fl->field);
            if (fit == sit->second.fields.end()) return false;
            off += fit->second.offset;
            ty = fit->second.ty;
            return true;
        }
        return false;
    }

    // ─────────────── aggregates, homes, places (K3 / K4 / K2) ───────────────

    // A struct or fixed array held BY VALUE (never a register value; always
    // moved with CopyBytes over value_bytes). Slices/lambdas are 2-word pairs.
    bool is_by_value_aggregate(const Type* t) const {
        return t && !t->is_slice && !t->is_lambda &&
               (t->array_len > 0 || is_registered_struct_ty(t));
    }
    bool is_pair_type(const Type* t) const { return t && (t->is_slice || t->is_lambda); }
    // An Aggregate value is a FRAME slot: a negative rbp/x29-relative offset.
    // Every Aggregate consumer checks this (repair R1): a zero or positive
    // offset (e.g. a globals-block offset mislabelled as a frame offset)
    // would address the saved FP/LR and the caller's frame.
    static bool agg_ok(const LoweredValue& v) {
        return v.kind == LoweredValue::Aggregate && v.frame_off < 0;
    }
    const Type* local_type_of(const std::string& name, const Type* fallback) const {
        auto it = local_types.find(name);
        return (it != local_types.end() && it->second) ? it->second : fallback;
    }
    // Unsigned integer type of a copy chunk (8/4/2/1 bytes).
    static const Type* chunk_type(int32_t w) {
        static const Type u8 = make_prim(Prim::U8);
        static const Type u16 = make_prim(Prim::U16);
        static const Type u32 = make_prim(Prim::U32);
        switch (w) { case 1: return &u8; case 2: return &u16; case 4: return &u32; default: return &type_i64(); }
    }
    static int32_t chunk_width(int32_t remaining) {
        return remaining >= 8 ? 8 : remaining >= 4 ? 4 : remaining >= 2 ? 2 : 1;
    }
    // An address result (IndexAddr / Add) lives only in the scratch register
    // until something clobbers it (the emitters do not give IndexAddr results
    // a home). Park it in an 8-byte slot and reload, so the returned vreg is
    // frame-backed and survives later loads, calls and chunked copies.
    VReg durable_addr(VReg a, Loc loc, bool is_gc_root = false) {
        int32_t slot = alloc_scoped(&type_i64());
        if (is_gc_root && ctx.use_gc_env) {
            add_gc_ptr_slot(slot);
            stmt_gc_temps.push_back(slot);
        }
        ThinInstr& st = emit(ThinOp::StoreFrame, 0, a, 0, loc);
        st.meta.frame_off = slot; st.meta.type = &type_i64(); st.meta.width = 8;
        VReg d = new_vreg(&type_i64());
        ThinInstr& ld = emit(ThinOp::LoadFrame, d, 0, 0, loc);
        ld.meta.frame_off = slot; ld.meta.type = &type_i64(); ld.meta.width = 8;
        return d;
    }

    // ── operand snapshots (GC-root-homed values, left-to-right) ──
    // Rule R2: operands evaluate left to right and an operand's value is fixed
    // when it is evaluated. Under precise GC a `*T`/lambda local is read live
    // from its (rooted) frame slot and no backend copies it anywhere unscanned,
    // so when a LATER operand of the same consumer assigns that variable the
    // earlier value is copied into a ROOTED statement temp (`__argsnap$N`,
    // zeroed at statement end) and the consumer reads it from there. This is
    // what the Win64 tree-walker's `__gcroot$` parks do. The reload is emitted
    // after the later operands, so passes see the operand's home written in
    // between and keep it.
    using FrameRanges = std::vector<std::pair<int64_t, int64_t>>;
    // (R2) Frame ranges of by-value locals that AssignExprs inside e write
    // (lambda bodies and heap writes excluded).
    void collect_local_writes(const Expr& e, FrameRanges& out) const {
        AstVisitor v;
        v.ef = [&](const Expr& n) {
            auto* a = ast_as<const AssignExpr*>(&n);
            if (!a || !a->target) return;
            const Expr* t = a->target.get();
            for (;;) {
                if (auto* fx = ast_as<const FieldExpr*>(t)) {
                    if (fx->base && fx->base->ty && fx->base->ty->is_gc_ref) return;
                    if (!fx->base) return;
                    t = fx->base.get(); continue;
                }
                if (auto* ix = ast_as<const IndexExpr*>(t)) {
                    if (ix->base && ix->base->ty && (ix->base->ty->is_slice || ix->base->ty->is_gc_ref)) return;
                    if (!ix->base) return;
                    t = ix->base.get(); continue;
                }
                break;
            }
            auto* id = ast_as<const Ident*>(t);
            if (!id || byref_cell_locals.count(id->name)) return;
            auto it = locals.find(id->name);
            if (it == locals.end()) return;
            auto tt = local_types.find(id->name);
            const int32_t w = local_width_bytes(tt != local_types.end() ? tt->second : nullptr, ctx.structs);
            out.push_back({int64_t(it->second), int64_t(it->second) + std::max<int32_t>(w, 8)});
        };
        v.expr(e);
    }
    // (R2) Locals whose storage a view (`x[..]`, `x.arr[..]`) can alias: a call may
    // write them through the slice.
    bool view_exposed_done = false;
    std::unordered_set<std::string> view_exposed;
    bool local_view_exposed(const std::string& name) {
        if (!view_exposed_done) {
            view_exposed_done = true;
            AstVisitor v;
            v.ef = [&](const Expr& n) {
                auto* ve = ast_as<const ViewExpr*>(&n);
                if (!ve) return;
                const Expr* t = ve->base.get();
                while (t) {
                    if (auto* fx = ast_as<const FieldExpr*>(t)) {
                        if (fx->base && fx->base->ty && fx->base->ty->is_gc_ref) return;
                        t = fx->base.get(); continue;
                    }
                    if (auto* ix = ast_as<const IndexExpr*>(t)) {
                        if (ix->base && ix->base->ty && (ix->base->ty->is_slice || ix->base->ty->is_gc_ref)) return;
                        t = ix->base.get(); continue;
                    }
                    break;
                }
                if (auto* id = ast_as<const Ident*>(t)) view_exposed.insert(id->name);
            };
            v.block(f.body);
        }
        return view_exposed.count(name) != 0;
    }
    // (R2) Does e contain any AssignExpr (covers =, compound +=/..., ++/--)?
    static bool expr_has_assign(const Expr& e) {
        bool found = false;
        AstVisitor v;
        v.ef = [&](const Expr& n) { if (!found && ast_as<const AssignExpr*>(&n)) found = true; };
        v.expr(e);
        return found;
    }
    // (R2) Does e contain a non-elided call (which may write through a view)?
    static bool expr_has_call(const Expr& e) {
        bool found = false;
        AstVisitor v;
        v.ef = [&](const Expr& n) { if (auto* c = ast_as<const CallExpr*>(&n)) if (!c->elided) found = true; };
        v.expr(e);
        return found;
    }
    // (R2) Does e assign through a slice view (`s[i] = v`, `s[i] += v`,
    // `n.arr[..][i] = v`)? That writes the viewed local without naming it, and
    // without a call, so it must count like a call for the view-exposed test.
    static bool expr_writes_via_slice(const Expr& e) {
        bool found = false;
        AstVisitor v;
        v.ef = [&](const Expr& n) {
            auto* a = ast_as<const AssignExpr*>(&n);
            if (!a || !a->target) return;
            const Expr* t = a->target.get();
            while (t) {
                if (auto* fx = ast_as<const FieldExpr*>(t)) {
                    if (fx->base && fx->base->ty && fx->base->ty->is_gc_ref) return;
                    t = fx->base.get(); continue;
                }
                if (auto* ix = ast_as<const IndexExpr*>(t)) {
                    if (ix->base && ix->base->ty && ix->base->ty->is_slice) { found = true; return; }
                    if (ix->base && ix->base->ty && ix->base->ty->is_gc_ref) return;
                    t = ix->base.get(); continue;
                }
                break;
            }
        };
        v.expr(e);
        return found;
    }
    // (R2) Frame range overlap test.
    static bool ranges_overlap(const FrameRanges& r, int64_t lo, int64_t hi) {
        for (const auto& x : r) if (lo < x.second && x.first < hi) return true;
        return false;
    }
    // (R2) frame_off of the ordinary LoadFrame that defined v (0 = not one).
    int32_t direct_frame_load_off(const LoweredValue& v) {
        if (v.vreg == 0 || v.kind == LoweredValue::Aggregate) return 0;
        auto& ins = cur_block().instrs;
        for (size_t k = ins.size(); k-- > 0;) {
            const ThinInstr& in = ins[k];
            if (in.dst != v.vreg) continue;
            if (in.op == ThinOp::LoadFrame && in.src1 == 0) return in.meta.frame_off;
            return 0;
        }
        return 0;
    }
    // (R2) Does v need a rooted snapshot because a later operand writes its home?
    bool needs_root_snapshot(const LoweredValue& v, const FrameRanges& later) {
        if (!ctx.use_gc_env || later.empty() || !v.ty || !(v.ty->is_gc_ref || v.ty->is_lambda)) return false;
        const int32_t off = direct_frame_load_off(v);
        if (off == 0) return false;
        const int64_t span = (v.kind == LoweredValue::Slice) ? 16 : 8;
        return ranges_overlap(later, off, int64_t(off) + span);
    }
    // (R2) Park v in a fresh rooted temp (both words of a lambda pair).
    int32_t snapshot_store(const LoweredValue& v, Loc loc) {
        int32_t tmp = alloc_temp(v.ty);
        stmt_gc_temps.push_back(v.ty->is_lambda ? tmp + 8 : tmp);
        ThinInstr& st = emit(ThinOp::StoreFrame, 0, v.vreg, 0, loc);
        st.meta.frame_off = tmp; st.meta.type = v.ty; st.meta.width = 8;
        return tmp;
    }

    // Tier 3 GC helpers for ThinIR lowering (portable across x64, ARM64, interp).
    void emit_gc_deref_check(VReg ptr_vreg, Loc loc) {
        ThinInstr& chk = emit(ThinOp::GcDerefCheck, 0, ptr_vreg, 0, loc);
        chk.meta.trap_reason = uint8_t(TrapReason::NullDeref);
        chk.meta.type = &type_i64();
        chk.meta.width = 8;
    }

    void emit_gc_write_barrier(VReg owner_vreg, VReg child_vreg, Loc loc) {
        if (!ctx.use_gc_env) return;
        const NativeSig* bsig = native_named("__ember_gc_write_barrier");
        if (!bsig || !bsig->fn_ptr) return;
        VReg res = new_vreg(&type_i64());
        ThinInstr in;
        in.op = ThinOp::CallNative;
        in.loc = loc;
        in.dst = res;
        in.args = { owner_vreg, child_vreg };
        in.arg_frame_offs = { -1, -1 };
        in.arg_types = { &type_i64(), &type_i64() };
        in.meta.native_name = "__ember_gc_write_barrier";
        in.native_fn = bsig->fn_ptr;
        in.ret_type = &type_i64();
        in.meta.type = &type_i64();
        in.meta.width = 8;
        emit_depth_check(loc);
        { in.tc_scope = cur_scope; cur_block().instrs.push_back(std::move(in)); }
    }

    VReg emit_gc_alloc_obj(int64_t size, const std::vector<uint32_t>& ref_offs,
                           const Type* res_ty, int32_t home_slot, Loc loc) {
        bool fits_mask = true;
        uint64_t mask = 0;
        for (uint32_t off : ref_offs) {
            if ((off & 7u) != 0 || (off / 8u) >= 64u) { fits_mask = false; break; }
            mask |= (1ull << (off / 8u));
        }
        const Type* rty = res_ty ? res_ty : &type_i64();
        if (fits_mask) {
            const NativeSig* sig = native_named("__ember_gc_alloc_obj");
            VReg sz = new_vreg(&type_i64());
            ThinInstr& sz_in = emit(ThinOp::ConstInt, sz, 0, 0, loc);
            sz_in.imm.i = size; sz_in.meta.type = &type_i64(); sz_in.meta.width = 8;
            VReg mk = new_vreg(&type_i64());
            ThinInstr& mk_in = emit(ThinOp::ConstInt, mk, 0, 0, loc);
            mk_in.imm.i = int64_t(mask); mk_in.meta.type = &type_i64(); mk_in.meta.width = 8;
            VReg dst = new_vreg(rty);
            ThinInstr in;
            in.op = ThinOp::CallNative;
            in.loc = loc;
            in.dst = dst;
            in.args = { sz, mk };
            in.arg_frame_offs = { -1, -1 };
            in.arg_types = { &type_i64(), &type_i64() };
            in.meta.native_name = "__ember_gc_alloc_obj";
            in.native_fn = sig ? sig->fn_ptr : nullptr;
            in.ret_type = rty;
            in.meta.type = rty;
            in.meta.width = 8;
            in.meta.frame_off = home_slot;
            emit_depth_check(loc);
            { in.tc_scope = cur_scope; cur_block().instrs.push_back(std::move(in)); }
            emit_gc_alloc_oom_check(dst, loc);
            return dst;
        }
        const NativeSig* sb = native_named("__ember_gc_ref_begin");
        const NativeSig* sa = native_named("__ember_gc_ref_add");
        const NativeSig* ss = native_named("__ember_gc_alloc_staged");
        {
            VReg tmp = new_vreg(&type_i64());
            ThinInstr in;
            in.op = ThinOp::CallNative; in.loc = loc; in.dst = tmp;
            in.meta.native_name = "__ember_gc_ref_begin";
            in.native_fn = sb ? sb->fn_ptr : nullptr;
            in.ret_type = &type_i64(); in.meta.type = &type_i64(); in.meta.width = 8;
            emit_depth_check(loc);
            { in.tc_scope = cur_scope; cur_block().instrs.push_back(std::move(in)); }
        }
        for (uint32_t off : ref_offs) {
            VReg ov = new_vreg(&type_i64());
            ThinInstr& oin = emit(ThinOp::ConstInt, ov, 0, 0, loc);
            oin.imm.i = int64_t(off); oin.meta.type = &type_i64(); oin.meta.width = 8;
            VReg tmp = new_vreg(&type_i64());
            ThinInstr in;
            in.op = ThinOp::CallNative; in.loc = loc; in.dst = tmp;
            in.args = { ov }; in.arg_frame_offs = { -1 }; in.arg_types = { &type_i64() };
            in.meta.native_name = "__ember_gc_ref_add";
            in.native_fn = sa ? sa->fn_ptr : nullptr;
            in.ret_type = &type_i64(); in.meta.type = &type_i64(); in.meta.width = 8;
            emit_depth_check(loc);
            { in.tc_scope = cur_scope; cur_block().instrs.push_back(std::move(in)); }
        }
        VReg sz = new_vreg(&type_i64());
        ThinInstr& sz_in = emit(ThinOp::ConstInt, sz, 0, 0, loc);
        sz_in.imm.i = size; sz_in.meta.type = &type_i64(); sz_in.meta.width = 8;
        VReg dst = new_vreg(rty);
        ThinInstr in;
        in.op = ThinOp::CallNative; in.loc = loc; in.dst = dst;
        in.args = { sz }; in.arg_frame_offs = { -1 }; in.arg_types = { &type_i64() };
        in.meta.native_name = "__ember_gc_alloc_staged";
        in.native_fn = ss ? ss->fn_ptr : nullptr;
        in.ret_type = rty; in.meta.type = rty; in.meta.width = 8;
        in.meta.frame_off = home_slot;
        emit_depth_check(loc);
        { in.tc_scope = cur_scope; cur_block().instrs.push_back(std::move(in)); }
        emit_gc_alloc_oom_check(dst, loc);
        return dst;
    }

    void emit_gc_alloc_oom_check(VReg ptr_vreg, Loc loc) {
        VReg zero = new_vreg(&type_i64());
        ThinInstr& z = emit(ThinOp::ConstInt, zero, 0, 0, loc);
        z.imm.i = 0; z.meta.type = &type_i64(); z.meta.width = 8;
        VReg ok = new_vreg(&type_bool());
        ThinInstr& c = emit(ThinOp::Cmp, ok, ptr_vreg, zero, loc);
        c.meta.cmp = 1; // Neq
        c.meta.type = &type_i64(); c.meta.width = 8;
        const uint32_t ok_bb = new_block();
        const uint32_t oom_bb = new_block();
        set_term_branch(ok, ok_bb, oom_bb);
        enter_block(oom_bb);
        set_term_trap(uint8_t(TrapReason::OutOfMemory), loc);
        enter_block(ok_bb);
    }

    void emit_gc_delete_obj(VReg ptr_vreg, Loc loc) {
        const NativeSig* sig = native_named("__ember_gc_delete_obj");
        VReg res = new_vreg(&type_i64());
        ThinInstr in;
        in.op = ThinOp::CallNative; in.loc = loc; in.dst = res;
        in.args = { ptr_vreg }; in.arg_frame_offs = { -1 }; in.arg_types = { &type_i64() };
        in.meta.native_name = "__ember_gc_delete_obj";
        in.native_fn = sig ? sig->fn_ptr : nullptr;
        in.ret_type = &type_i64(); in.meta.type = &type_i64(); in.meta.width = 8;
        emit_depth_check(loc);
        { in.tc_scope = cur_scope; cur_block().instrs.push_back(std::move(in)); }
    }
    // K4: give a slice/lambda pair a durable 16-byte frame home. A pair fresh
    // out of a call / MakeSlice / computed load lives only in the result
    // registers; the next call or load clobbers them and an emitter that
    // reloads it would read stale registers. Store both words to a fresh
    // temp and reload (the reloaded vregs are frame-backed). No-op when the
    // pair is already homed (a frame load).
    LoweredValue home_slice(const LoweredValue& v, Loc loc) {
        if (v.kind != LoweredValue::Slice) return v;
        if (v.homed) return v;
        if (v.vreg == 0 || !is_pair_type(v.ty)) {
            fail("slice/lambda value with no lowering");
            return v;
        }
        int32_t tmp = alloc_scoped(v.ty);
        if (ctx.use_gc_env && v.ty && v.ty->is_lambda) stmt_gc_temps.push_back(tmp + 8);
        ThinInstr& st = emit(ThinOp::StoreFrame, 0, v.vreg, 0, loc);
        st.meta.frame_off = tmp; st.meta.type = v.ty; st.meta.width = 8;
        return load_scalar_local(tmp, v.ty, loc);
    }
    // Copy `len` bytes from [addr + disp] (a frame-backed pointer vreg) into
    // the frame slot at dst_off: chunked exact-width loads + exact-width
    // stores (CopyBytes has no pointer-SOURCE form in the emitters).
    void copy_addr_to_frame(VReg addr, int32_t disp, int32_t dst_off, int32_t len, Loc loc) {
        // RC30: every chunk value shares ONE 8-byte home (see chunk_home_off).
        if (len > 0 && chunk_home_off == 0)
            chunk_home_off = alloc_temp(&type_i64());
        for (int32_t k = 0; k < len; ) {
            int32_t c = chunk_width(len - k);
            const Type* ct = chunk_type(c);
            VReg v = new_vreg(ct);
            ThinInstr& ld = emit(ThinOp::LoadFrame, v, addr, 0, loc);
            ld.meta.field_off = disp + k; ld.meta.frame_off = chunk_home_off;
            ld.meta.type = ct; ld.meta.width = c;
            ThinInstr& st = emit(ThinOp::StoreFrame, 0, v, 0, loc);
            st.meta.frame_off = dst_off + k; st.meta.type = ct; st.meta.width = c;
            st.meta.field_off = 1;  // exact width
            k += c;
        }
    }
    // Copy `len` bytes from the frame slot at src_off to [addr + disp].
    void copy_frame_to_addr(int32_t src_off, VReg addr, int32_t disp, int32_t len, Loc loc) {
        VReg dst = addr;
        if (disp != 0) {
            VReg a2 = new_vreg(&type_i64());
            ThinInstr& ad = emit(ThinOp::Add, a2, addr, 0, loc);
            ad.imm.i = disp; ad.meta.type = &type_i64(); ad.meta.width = 8;
            dst = a2;
        }
        copy_frame_vptr(dst, src_off, len, loc);
    }
    // Materialize a by-value aggregate held in the globals block into a frame
    // temp and return it as an Aggregate value.
    LoweredValue global_aggregate_value(int32_t goff, const Type* t, Loc loc) {
        int32_t tmp = acquire_value_temp(t);  // RC30: pooled
        copy_global_frame(tmp, goff, value_bytes(t, ctx.structs), loc);
        return { LoweredValue::Aggregate, 0, tmp, t };
    }

    // Bind a struct-pattern capture `name` (type ft) as a local taken from
    // the subject's field at src_off. A scalar capture is read with a typed
    // load (the width and sign of the field, as the pattern's literal fields
    // are) and stored back as one whole normalised word, so a bool, u8, i16 or
    // f32 reads back exactly and no stale stack byte is left in the slot. The
    // emitters allow CopyBytes only inside aggregate locals, so only a struct
    // or a fixed array is moved with CopyBytes; a slice / lambda pair is
    // loaded and stored as its two words.
    void bind_struct_capture(const std::string& name, const Type* ft, int32_t src_off, Loc loc) {
        int32_t cap_off = alloc_local(name, ft);
        if (!is_by_value_aggregate(ft)) {
            LoweredValue v = load_scalar_local(src_off, ft, loc);
            if (non_serializable) return;
            store_scalar_local(v, cap_off, loc);
            return;
        }
        copy_frame_frame(cap_off, src_off, value_bytes(ft, ctx.structs), loc);
    }

    // An addressable location: a frame slot, a globals-block slot, or a
    // pointer vreg + displacement (an element reached through IndexAddr).
    struct Place {
        enum Kind { None, Frame, Global, Addr } kind = None;
        int32_t off = 0;          // Frame: rbp offset; Global: byte offset; Addr: displacement
        VReg addr = 0;            // Addr: pointer vreg
        VReg owner = 0;           // Addr: owning GC object base vreg (0 if non-GC / slice / untracked)
        const Type* ty = nullptr; // type of the value stored there
        bool embedded = false;    // inside an aggregate (not a whole named variable)
        bool durable = false;     // Addr: `addr` is frame-backed
    };
    // Resolve an lvalue-shaped expression (Ident, FieldExpr chain, IndexExpr
    // chain over local/global/slice/element bases) to a Place, emitting the
    // index evaluation + bounds checks + address arithmetic once. `durable`
    // asks for a frame-backed address (needed when more code is lowered
    // before every use of it). Returns false (after fail()) when the shape
    // cannot be addressed. `for_store` (assignment / compound targets, R6):
    // the place must be real storage — a by-value struct / fixed-array
    // RVALUE base (a ternary, an assignment, a call) is never materialized
    // into a throwaway temp (the store would be dropped, or land in the
    // assignment's SOURCE variable). Slice bases alias storage and stay OK.
    bool resolve_place(const Expr& e, Place& p, bool durable, bool for_store = false);
    LoweredValue read_place(const Place& p, Loc loc);
    void store_place(const Place& p, const LoweredValue& lv, Loc loc);

    // ─────────────── the lowering: expressions ───────────────
    LoweredValue lower_expr(const Expr& ex);
    LoweredValue lower_string_lit(const StringLit& lit, bool readonly_sink, Loc loc);
    // lower a call expr, optionally with a hidden-dest frame offset (struct return into a
    // known slot) or a hidden-dest vreg (struct return through a runtime ptr). For non-
    // struct returns these are unused. Returns the call's LoweredValue.
    LoweredValue lower_call(const CallExpr& c, int32_t hidden_dest_off, VReg hidden_dest_vreg, Loc loc);
    // store an rvalue (lv) into an assignment target (Ident / IndexExpr / FieldExpr).
    void store_to_target(const Expr& target, const LoweredValue& lv, Loc loc);

    // RC32: evaluate a match-arm guard (a bool expression) in the current
    // block and terminate it: guard != 0 -> on_true, guard == 0 -> on_false.
    void emit_guard_branch(const Expr& guard, uint32_t on_true, uint32_t on_false, Loc loc) {
        LoweredValue gv = lower_expr(guard);
        if (non_serializable) return;
        if (gv.kind != LoweredValue::Scalar || gv.vreg == 0) {
            fail("match guard has no scalar lowering");
            return;
        }
        const Type* gt = gv.ty ? gv.ty : &type_bool();
        VReg zero = new_vreg(gt);
        ThinInstr& z = emit(ThinOp::ConstInt, zero, 0, 0, loc);
        z.imm.i = 0; z.meta.type = gt; z.meta.width = value_bytes(gt, ctx.structs);
        VReg gbool = new_vreg(&type_bool());
        ThinInstr& cb = emit(ThinOp::Cmp, gbool, gv.vreg, zero, loc);
        cb.meta.cmp = 0; cb.meta.type = gt; cb.meta.width = value_bytes(gt, ctx.structs);
        cb.meta.is_unsigned = gt->is_uint() ? 1 : 0;
        set_term_branch(gbool, on_false, on_true);  // guard == 0 -> on_false
    }
    // GA-LANG-07 stage 2: one pattern item of a multi-value / range arm. `get_subj` yields the
    // subject vreg at the point of use. A single value is `s == v`; a range is `s >= lo && s <= hi`
    // (signed or unsigned like the subject). Branches to on_true / on_false, leaving no open block.
    template <class GetSubj>
    void emit_pat_item(GetSubj get_subj, const Expr& lo, const Expr* hi, const Type* st,
                       uint32_t on_true, uint32_t on_false, Loc loc) {
        auto cmp = [&](VReg a, VReg b, uint8_t op) {
            VReg c = new_vreg(&type_bool());
            ThinInstr& cb = emit(ThinOp::Cmp, c, a, b, loc);
            cb.meta.cmp = op; cb.meta.type = st; cb.meta.width = value_bytes(st, ctx.structs);
            cb.meta.is_unsigned = (st && st->is_uint()) ? 1 : 0;
            cb.meta.is_f32 = (st && st->prim == Prim::F32) ? 1 : 0;
            return c;
        };
        VReg sv = get_subj();
        LoweredValue lv = lower_expr(lo);
        if (!hi) { set_term_branch(cmp(sv, lv.vreg, 0), on_true, on_false); return; }
        uint32_t mid = new_block();
        set_term_branch(cmp(sv, lv.vreg, 5), mid, on_false);   // subject >= lo
        enter_block(mid);
        VReg sv2 = get_subj();
        LoweredValue hv = lower_expr(*hi);
        set_term_branch(cmp(sv2, hv.vreg, 3), on_true, on_false);   // subject <= hi
    }

    // RC32: the default dispatch after a match's compare chain. Sema allows at
    // most one `_` arm; it is tried after every pattern arm (source position
    // does not matter, as before). A guarded `_` runs only when its guard is
    // true; otherwise no arm runs (it used to be taken unconditionally).
    void emit_match_default(const MatchStmt& ms, int wildcard_idx,
                            const std::vector<uint32_t>& arm_labels, uint32_t end_label, Loc loc) {
        if (wildcard_idx < 0) { set_term_jmp(end_label); return; }
        const MatchArm& wa = ms.arms[size_t(wildcard_idx)];
        if (!wa.guard) { set_term_jmp(arm_labels[size_t(wildcard_idx)]); return; }
        emit_guard_branch(*wa.guard, arm_labels[size_t(wildcard_idx)], end_label, loc);
    }

    // ─────────────── the lowering: statements / blocks ───────────────
    void lower_block(const Block& b);
    void lower_stmt(const Stmt& s);

    // ─────────────── defer cleanup (mirrors CG) ───────────────
    bool has_active_cleanups() const {
        for (const auto& scope : cleanup_scopes)
            if (!scope.reached_sites.empty()) return true;
        return false;
    }
    void emit_defer_site(size_t index, Loc loc) {
        if (lowering_failed) return;   // the function is refused already; more copies of its cleanups would only use memory
        DeferSite& site = defer_sites[index];
        // load flag; if !=0, clear it, eval the defer expr in the saved binding env.
        VReg flag = new_vreg(&type_i64());
        ThinInstr& ld = emit(ThinOp::LoadFrame, flag, 0, 0, loc);
        ld.meta.frame_off = site.flag_offset; ld.meta.type = &type_i64(); ld.meta.width = 8;
        VReg zero = new_vreg(&type_i64());
        ThinInstr& z = emit(ThinOp::ConstInt, zero, 0, 0, loc); z.imm.i = 0; z.meta.type = &type_i64();
        VReg cond = new_vreg(&type_bool());
        ThinInstr& c = emit(ThinOp::Cmp, cond, flag, zero, loc);
        c.meta.cmp = 0; c.meta.type = &type_i64(); c.meta.width = 8;  // flag == 0 ?
        uint32_t run_bb = new_block();
        uint32_t after_bb = new_block();
        set_term_branch(cond, after_bb, run_bb);  // flag==0 -> skip(after), else run
        // run_bb: clear flag, eval defer expr in saved env
        enter_block(run_bb);
        {
            ThinInstr& clr = emit(ThinOp::StoreFrame, 0, zero, 0, loc);
            clr.meta.frame_off = site.flag_offset; clr.meta.type = &type_i64(); clr.meta.width = 8;
            auto saved_locals = locals;
            auto saved_types = local_types;
            locals = site.locals_at_decl;
            local_types = site.types_at_decl;
            lower_expr(*site.stmt->expr);
            locals = std::move(saved_locals);
            local_types = std::move(saved_types);
        }
        if (cur_block().term.kind == TermKind::None) set_term_jmp(after_bb);
        // skip path falls into after_bb; continue lowering there
        enter_block(after_bb);
    }
    void emit_cleanup_scope(size_t index, Loc loc) {
        const auto& reached = cleanup_scopes[index].reached_sites;
        for (auto it = reached.rbegin(); it != reached.rend(); ++it)
            if (defer_sites[*it].lowered) emit_defer_site(*it, loc);   // a defer that stands below this exit has not run: nothing to do, and its names do not exist yet
        if (ctx.use_gc_env && cur_block().term.kind == TermKind::None) {
            for (int32_t off : cleanup_scopes[index].gc_slots)
                emit_zero_gc_slot(off, loc);
        }
    }
    // Tier 4: pop catch_depth by (active_try_depth - retained) before a
    // return/break/continue that exits one or more enclosing try handlers.
    // Emits a CatchCleanup with imm = the pop count (0 = no try handlers to
    // unwind -> emits nothing). Mirrors CG::emit_catch_unwind_to.
    void emit_catch_unwind(int32_t retained, Loc loc) {
        int32_t pops = active_try_depth - retained;
        if (pops <= 0) return;
        ThinInstr& in = emit(ThinOp::CatchCleanup, 0, 0, 0, loc);
        in.imm.i = int64_t(pops);
        in.meta.type = &type_i64(); in.meta.width = 8;
    }

    void emit_cleanups_to(size_t retained_depth, Loc loc) {
        for (size_t n = cleanup_scopes.size(); n > retained_depth; --n)
            emit_cleanup_scope(n - 1, loc);
    }
    // GA-LANG-01
    int32_t unwind_slot() {
        if (unwind_off == 0) {
            auto saved_locals = locals; auto saved_types = local_types;
            unwind_off = alloc_temp(&type_i64());
            locals = std::move(saved_locals); local_types = std::move(saved_types);
        }
        return unwind_off;
    }
    // GA-LANG-15: preserve thrown_type_id across unwind-pad defers.
    int32_t unwind_tag_slot() {
        if (unwind_tag_off == 0) {
            auto saved_locals = locals; auto saved_types = local_types;
            unwind_tag_off = alloc_temp(&type_i64());
            locals = std::move(saved_locals); local_types = std::move(saved_types);
        }
        return unwind_tag_off;
    }
    // GA-LANG-13 Slice 2: preserve thrown payload bytes across unwind-pad defers
    // and throw-site defers. Layout: [0..8) int64_t len, [8..8+MAX) payload bytes.
    int32_t unwind_payload_slot() {
        if (unwind_payload_off == 0) {
            unwind_payload_off = alloc_raw_bytes(8 + context_t::MAX_THROWN_PAYLOAD_BYTES);
        }
        return unwind_payload_off;
    }
    bool scopes_have_sites_from(size_t mark) const {
        for (size_t i = mark; i < cleanup_scopes.size(); ++i)
            if (!cleanup_scopes[i].reached_sites.empty()) return true;
        return false;
    }
    void emit_unwind_frame(ThinOp op, VReg dst, VReg src, Loc loc) {
        ThinInstr& in = emit(op, dst, src, 0, loc);
        in.meta.frame_off = unwind_slot(); in.meta.type = &type_i64(); in.meta.width = 8;
    }

    // ─────────────── post-lowering structural sweep (R1 / R4) ───────────────
    static bool op_requires_src1(ThinOp op) {
        // a superset of ember_pass.cpp sem_requires_src1 (it adds BoundsCheck
        // and Throw)
        switch (op) {
        case ThinOp::Move:
        case ThinOp::Add: case ThinOp::Sub: case ThinOp::Mul:
        case ThinOp::Div: case ThinOp::Mod:
        case ThinOp::And: case ThinOp::Or: case ThinOp::Xor:
        case ThinOp::Shl: case ThinOp::Shr:
        case ThinOp::Neg: case ThinOp::Not: case ThinOp::BitNot:
        case ThinOp::FAdd: case ThinOp::FSub: case ThinOp::FMul:
        case ThinOp::FDiv: case ThinOp::FMod:
        case ThinOp::Cmp: case ThinOp::Cast:
        case ThinOp::BoundsCheck: case ThinOp::Throw:
        case ThinOp::CallIndirect:
            return true;
        default:
            return false;
        }
    }
    // R10 / F32: a by-value struct type is prim == Void; an opaque host handle
    // is prim == I64 with the same struct_name field. A handle type whose name
    // is ALSO a registered struct would be a scalar to one consumer and a
    // by-pointer struct to another (the emitters look structs up by name):
    // an ABI type confusion. Sema rejects the collision; refuse it here too.
    bool handle_struct_collision(const Type* t) const {
        for (int depth = 0; t && depth < 64; ++depth, t = t->elem.get()) {
            if (!t->struct_name.empty() && t->prim != Prim::Void &&
                ctx.structs && ctx.structs->count(t->struct_name))
                return true;
        }
        return false;
    }
    void validate_lowered_ir() {
        auto bad = [&](const ThinInstr& in, const char* what) {
            fail(std::string("internal: ") + what + " in IR op #" + std::to_string(int(in.op)) +
                 " (line " + std::to_string(in.loc.line) + ")");
        };
        if (handle_struct_collision(f.ret.get())) {
            fail("return type names both a host handle type and a registered struct");
            return;
        }
        for (const auto& prm : f.params) {
            if (handle_struct_collision(prm.ty.get())) {
                fail("parameter type names both a host handle type and a registered struct");
                return;
            }
        }
        for (const auto& blk : out.blocks) {
            for (const auto& in : blk.instrs) {
                if (handle_struct_collision(in.meta.type) || handle_struct_collision(in.ret_type)) {
                    bad(in, "type names both a host handle type and a registered struct"); return;
                }
                for (const Type* at : in.arg_types)
                    if (handle_struct_collision(at)) { bad(in, "argument type names both a host handle type and a registered struct"); return; }
                if (op_requires_src1(in.op) && in.src1 == 0) { bad(in, "operand VReg 0"); return; }
                switch (in.op) {
                case ThinOp::LoadFrame:
                    if (in.src1 == 0 && in.meta.frame_off >= 0) { bad(in, "non-negative frame offset"); return; }
                    break;
                case ThinOp::StoreFrame:
                    if (in.src1 == 0) { bad(in, "operand VReg 0"); return; }
                    if (in.src2 == 0 && in.meta.frame_off >= 0) { bad(in, "non-negative frame offset"); return; }
                    break;
                case ThinOp::StoreAddr:
                    if (in.src1 == 0 || in.src2 == 0) { bad(in, "operand VReg 0"); return; }
                    break;
                case ThinOp::IntOverflowCheck:
                    if (in.src1 == 0) { bad(in, "operand VReg 0"); return; }
                    break;
                case ThinOp::GcDerefCheck:
                    if (in.src1 == 0) { bad(in, "operand VReg 0"); return; }
                    break;
                case ThinOp::CopyBytes: {
                    const bool glob = in.meta.base_kind == AbsFixup::GlobalsBase;
                    if (in.dst != 0) {                        // -> [ptr]: source frame unless global
                        if (!glob && in.meta.field_off >= 0) { bad(in, "non-negative frame offset"); return; }
                    } else if (glob && in.src1 != 0) {        // frame -> global
                        if (in.meta.field_off >= 0) { bad(in, "non-negative frame offset"); return; }
                    } else if (glob) {                        // global -> frame
                        if (in.meta.frame_off >= 0) { bad(in, "non-negative frame offset"); return; }
                    } else {                                  // frame -> frame
                        if (in.meta.frame_off >= 0 || in.meta.field_off >= 0) { bad(in, "non-negative frame offset"); return; }
                    }
                    break;
                }
                case ThinOp::TryCatch: case ThinOp::CatchEntry:
                    if (in.meta.frame_off >= 0) { bad(in, "non-negative frame offset"); return; }
                    break;
                default:
                    // every other frame_off is a result home / frame base: never above x29
                    if (in.meta.frame_off > 0) { bad(in, "positive frame offset"); return; }
                    break;
                }
                for (size_t a = 0; a < in.arg_frame_offs.size(); ++a) {
                    const int32_t afo = in.arg_frame_offs[a];
                    if (afo != -1 && afo >= 0) { bad(in, "non-negative argument frame offset"); return; }
                    if (afo == -1 && a < in.args.size() && in.args[a] == 0) { bad(in, "argument VReg 0"); return; }
                }
            }
            if (blk.term.kind == TermKind::Branch && blk.term.cond == 0) {
                fail("internal: branch on VReg 0");
                return;
            }
        }
    }

    // ─────────────── the entry point ───────────────
    ThinFunction run() {
        out.name = f.name;
        if (!f.ns.empty()) out.display_name = f.ns + "::" + f.name;
        out.slot = f.slot;
        out.ret_type = f.ret.get();

        // Merge @obf annotations on top of ctx.obf (mirrors compile_func).
        for (auto& ann : f.annotations) {
            if (ann.name == "obf") {
                for (auto& a : ann.args) {
                    if (a == "mba" || a == "\"mba\"")       obf.mba = true;
                    if (a == "opaque" || a == "\"opaque\"") obf.opaque = true;
                }
            }
            if (ann.name == "obf_keyed") { obf.keyed = true; }
        }

        // K1-LAMBDA-ENV-UAR (round 2, RC0): sema marks a fn whose possibly-
        // capturing lambda escapes its frame (stored in a global, returned,
        // handed to a retaining or opaque callee). Without GC lambda
        // environments the env is a temp in THIS frame: once the frame
        // returns, the lambda's captured words (captured fn handles included)
        // read back whatever the stack holds next — a forged handle / slice
        // is a sandbox escape. Never lower such a fn. Checked before the obf
        // fallback so no backend (arm64, x86 IR, WASM interpreter) builds it.
        if (f.lambda_env_escapes && !ctx.use_gc_env) {
            out.non_serializable = true;
            out.non_serializable_reason =
                "IR lowering: fn '" + f.name + "': a lambda capture environment escapes the "
                "frame that created it; compile with GC lambda environments "
                "(CodeGenCtx::use_gc_env)";
            out.blocks.clear();
            return std::move(out);
        }

        // Obf fallback (Stage A): the transforms have no ThinOp representation.
        // On Linux SysV x64 (ThinIR-only), standalone @obf_keyed is lowered via
        // ThinFunction::obf_keyed and emitted as a CPUID.1:EAX gate in emit_x64.
        if (obf.mba || obf.opaque || obf.keyed) {
#if defined(__linux__) && defined(__x86_64__)
            if (obf.keyed && !obf.mba && !obf.opaque) {
                out.obf_keyed = true;
            } else
#endif
            {
                out.non_serializable = true;
                out.non_serializable_reason =
                    "obfuscation transforms (MBA/opaque/keyed) have no ThinOp representation; "
                    "falling back to tree-walker at Stage A";
                out.blocks.clear();
                return std::move(out);
            }
        }

        // ForEachStmt + MatchStmt are now lowered to ThinFunction IR (Phase
        // 6d). No non_serializable gate here — the prescan/count/lowering passes
        // all handle them. struct-destructure match arms whose lowering is not
        // yet implemented set non_serializable per-arm (see lower_stmt).
        //
        // #21 coroutines (plan_MACOS_ARM64.md Phase 8): `yield` IS lowered to
        // ThinFunction IR here — as a 1-arg CallNative to __ember_coro_yield
        // (see lower_stmt's YieldStmt case). On ARM64 (ThinIR-only, no tree-
        // walker) this is the ONLY path, so the old "fall back to tree-walker"
        // gate is removed. The native performs the cooperative context switch
        // (ember_ctx_switch on Darwin / SwitchToFiber on Windows); the IR just
        // emits the call + continues after the resume. prescan_stmt counts
        // the yield native call in max_args (the reserved arg-temps area).

        // #20: if this is a synthetic lambda fn, set up the capture map so the
        // Ident lowering loads captures from [env_ptr + offset]. The __env
        // param is params[0]; its frame slot is assigned during the param-spill
        // plan below (recorded into lambda_env_off). Mirrors compile_tree_walker_
        // (codegen.cpp:5474-5481).
        if (f.is_lambda) {
            compiling_lambda = true;
            for (size_t i = 0; i < f.lambda_captures.size(); ++i) {
                lambda_captures[f.lambda_captures[i]] = {
                    f.lambda_capture_offsets[i],
                    f.lambda_capture_types[i].get(),
                    i < f.lambda_capture_by_ref.size() && f.lambda_capture_by_ref[i]
                };
            }
        }

        // --- frame plan (mirror compile_func) ---
        prescan_block(f.body);

        next_local_off = 0;
        next_local_off += 8;            // rbx save slot
        rbx_save_offset = -next_local_off;  // -8
        // Precise GC: reserve a 24-byte GcFrameRecord region (prev/frame_base/
        // map) right after rbx_save so its offsets are deterministic. Only when
        // use_gc_env (the GC heap env backend); otherwise no record + no
        // maintenance (byte-identical to the pre-GC IR path).
        int32_t gc_rec_off = 0, gc_rec_base_off = 0, gc_rec_map_off = 0;
        if (ctx.use_gc_env) {
            next_local_off += 24;
            gc_rec_off = -next_local_off;
            gc_rec_base_off = gc_rec_off + 8;
            gc_rec_map_off = gc_rec_off + 16;
        }

        int32_t locals_area = 8;        // rbx save
        if (ctx.use_gc_env) locals_area += 24;  // GC frame record region
        for (size_t i = 0; i < f.params.size(); ++i)
            locals_area += local_width_bytes(f.params[i].ty.get(), ctx.structs);
        if (returns_struct_by_ptr()) locals_area += 8;

        // sum_bytes over body (LetStmt widths)
        std::function<void(const Block&)> sum_bytes = [&](const Block& b) {
            for (auto& s : b.stmts) {
                if (auto* ls = ast_as<const LetStmt*>(s.get()))
                    locals_area += local_width_bytes(ls->init ? ls->init->ty : ls->ty.get(), ctx.structs);
                if (auto* is = ast_as<const IfStmt*>(s.get()))
                    walk_if_chain(*is, [](const Expr&){}, [&](const Block& b){ sum_bytes(b); });
                if (auto* ws = ast_as<const WhileStmt*>(s.get())) sum_bytes(ws->body);
                if (auto* ds = ast_as<const DoWhileStmt*>(s.get())) sum_bytes(ds->body);
                if (auto* fe = ast_as<const ForEachStmt*>(s.get())) {
                    // for-each allocates: (handle|ptr)(8) + len(8) + idx(8) +
                    // var(elem_width). 24 covers the three i64 internal slots;
                    // the var slot width is local_width_bytes(elem_ty) (8 for a
                    // scalar). Mirrors CG's sum_bytes ForEachStmt (array-handle +
                    // slice both allocate 24 + var).
                    const Type* et = fe->array_elem_ty
                        ? fe->array_elem_ty
                        : (fe->iter && fe->iter->ty && fe->iter->ty->elem ? fe->iter->ty->elem.get() : nullptr);
                    locals_area += 24;  // (handle|ptr) + len + idx
                    locals_area += local_width_bytes(et, ctx.structs);  // var
                    sum_bytes(fe->body);
                }
                if (auto* bs = ast_as<const BlockStmt*>(s.get())) { if (!(bs->tc_scope && share_slots)) sum_bytes(bs->block); }   // a shared scope is sized by the lowering itself
                if (auto* fs = ast_as<const ForStmt*>(s.get())) {
                    if (fs->init) locals_area += local_width_bytes(fs->init->init ? fs->init->init->ty : fs->init->ty.get(), ctx.structs);
                    sum_bytes(fs->body);
                }
                if (auto* sw = ast_as<const SwitchStmt*>(s.get()))
                    for (auto& c : sw->cases) sum_bytes(c.body);
                if (auto* ms = ast_as<const MatchStmt*>(s.get())) {
                    // match allocates a subject frame slot for the literal/enum
                    // path (the IR holds the subject across the compare chain in
                    // a frame slot, unlike the tree-walker which holds it in r10).
                    // struct-destructure match uses the subject's existing local
                    // slot, so the 8 bytes is a conservative over-reservation.
                    // Recurse into each arm body for nested locals (a general
                    // arm can contain LetStmts).
                    locals_area += 8;  // subject slot
                    for (auto& arm : ms->arms) sum_bytes(arm.body);
                }
                // Tier 4: each try/catch allocates one i64 catch-variable slot
                // (alloc_local in lower_stmt's TryCatchStmt case). Recurse into
                // both try + catch bodies for nested locals (mirrors CG's
                // sum_bytes).
                if (auto* tc = ast_as<const TryCatchStmt*>(s.get())) {
                    locals_area += 8 * (int32_t(tc->catches.size()) + 1);  // catch var(s) + optional tag slot
                    sum_bytes(tc->try_body);
                    for (const auto& cc : tc->catches) sum_bytes(cc.body);
                }
            }
        };
        sum_bytes(f.body);

        // NOTE (Fu@429): these count_*_temps pre-passes are an ESTIMATE of the
        // compiler temporaries (they miss some ad-hoc temps, e.g. global
        // aggregate/element copies, slice homes, address slots). That is safe
        // only because the post-lowering reconciliation below recomputes the
        // frame from the ACTUAL next_local_off + spill slots and grows
        // frame_size; never trust the pre-count alone for frame extent.
        // RC30: struct value temps are pooled during lowering, so a per-site
        // pre-count (count_struct_temps_*) over-states the frame by one temp
        // per textual site — enough to push a function with many struct-value
        // sites of a big struct past THIN_MAX_FRAME_BYTES although the lowered
        // frame fits. It is no longer added to the estimate: every frame byte
        // the lowering hands out comes from alloc_local (next_local_off) or a
        // spill slot, and the reconciliation below sizes the frame from that
        // ACTUAL extent.
        int32_t arr_temp_bytes = 0;    count_arr_temps_block(f.body, arr_temp_bytes);       locals_area += arr_temp_bytes;
        int32_t str_temp_bytes = 0;    count_str_temps_block(f.body, str_temp_bytes);       locals_area += str_temp_bytes;
        // Short-circuit (&&/||) result temps: the IR lowering materializes the
        // 0/1 result into a FRAME-BACKED vreg (defined in the false/true blocks,
        // joined in the end block). A join-block vreg MUST be frame-backed (the
        // emit's in-rax model is unsound across a join when an intervening instr
        // clobbers rax), so the lowering allocates a bool temp per &&/||. The
        // tree-walker needs no such temp (it keeps the result in rax inline), so
        // this is an IR-path-only 8 bytes per &&/|| — value-equivalent, not
        // byte-identical (the Stage-A contract).
        int32_t logical_temp_bytes = 0; count_logical_temps_block(f.body, logical_temp_bytes); locals_area += logical_temp_bytes;

        collect_defers(f.body);
        locals_area += int32_t(defer_sites.size()) * 8;

        int32_t arg_temps_area = max_args * 8;
        arg_temps_base = -(locals_area + 8);
        // Frame-extent arithmetic in int64 + checked against MAX_FRAME_SIZE
        // before the round16 + int32 assignment, so a pathological locals_area
        // / arg_temps_area overflow wraps loudly instead of producing a tiny
        // frame_size with huge negative offsets.
        int64_t total64 = int64_t(locals_area) + int64_t(arg_temps_area) + 16;
        int32_t total32 = 0;
        if (!checked_frame_cast(total64, total32)) {
            non_serializable = true;
            non_serializable_reason = "stack frame exceeds supported maximum (locals + arg temps overflow)";
        }
        frame_size = round16(total32);

        // --- param-spill plan (mirror compile_func) ---
        int32_t total_words = returns_struct_by_ptr() ? 1 : 0;
        for (auto& p : f.params) total_words += words_for_type(p.ty.get(), ctx.structs);

        if (returns_struct_by_ptr()) {
            next_local_off += 8;
            struct_ret_ptr_offset = -next_local_off;
            ThinFramePlan::ParamSpill ps;
            ps.name = "__struct_ret_ptr";
            ps.ty = nullptr;
            ps.off = struct_ret_ptr_offset;
            ps.word0 = 0; ps.nwords = 1;
            out.frame.params.push_back(std::move(ps));
        }
        int32_t param_word = returns_struct_by_ptr() ? 1 : 0;
        for (size_t i = 0; i < f.params.size(); ++i) {
            const Type* pt = f.params[i].ty.get();
            int wcount = words_for_type(pt, ctx.structs);
            bool is_struct = is_by_value_aggregate(pt);
            int32_t off = alloc_local(f.params[i].name, pt);
            if (f.is_lambda && i == 0) {
                lambda_env_off = off;  // #20: record __env's frame slot
                // Precise GC: the __env param holds the heap env pointer (a GC
                // object pointer) for the lambda fn's whole frame. Record it
                // (mirrors CG codegen.cpp:5710-5712).
                if (ctx.use_gc_env) add_gc_ptr_slot(off);
            }
            ThinFramePlan::ParamSpill ps;
            ps.name = f.params[i].name; ps.ty = pt; ps.off = off;
            ps.word0 = param_word; ps.nwords = wcount;
            if (is_struct) {
                int32_t struct_bytes = agg_size(pt);
                int32_t byte_pos = 0;
                for (int w = 0; w < wcount; ++w) {
                    int32_t word_bytes = std::min<int32_t>(8, struct_bytes - byte_pos);
                    (void)word_bytes;  // c3 reads nwords + the struct type to trim the last word
                    byte_pos += std::min<int32_t>(8, struct_bytes - byte_pos);
                }
            }
            out.frame.params.push_back(std::move(ps));
            param_word += wcount;
        }
        // defer flag slots
        for (auto& site : defer_sites) {
            next_local_off += 8;
            site.flag_offset = -next_local_off;
        }

        out.frame.frame_size = frame_size;
        out.frame.rbx_save_offset = rbx_save_offset;
        out.frame.gc_rec_off = gc_rec_off;
        out.frame.gc_rec_base_off = gc_rec_base_off;
        out.frame.gc_rec_map_off = gc_rec_map_off;
        out.frame.struct_ret_ptr_offset = returns_struct_by_ptr() ? struct_ret_ptr_offset : 0;
        out.frame.arg_temps_base = arg_temps_base;
        out.frame.next_local_off = next_local_off;  // body lowering continues from here
        out.frame.returns_struct_by_ptr = returns_struct_by_ptr();

        // --- entry block: budget check at function entry (gated) ---
        new_block();  // blocks[0] = entry
        enter_block(0);
        emit_budget_check(block_cost(f.body), f.loc);

        // Tier 3 GC by-ref shared mutable cells for parameters captured by `&`:
        // box each `is_byref_cell` parameter into an 8-byte GC cell and replace
        // its frame slot with the rooted `cell_ptr`.
        if (ctx.use_gc_env) {
            for (size_t i = 0; i < f.params.size(); ++i) {
                if (!f.params[i].is_byref_cell) continue;
                const Type* pt = f.params[i].ty.get();
                int32_t off = locals.find(f.params[i].name)->second;
                LoweredValue init_val = load_scalar_local(off, pt, f.params[i].loc);
                int32_t init_save = alloc_temp(pt);
                store_scalar_local(init_val, init_save, f.params[i].loc);
                std::vector<uint32_t> cell_refs;
                if (pt && pt->is_gc_ref) cell_refs.push_back(0);
                int32_t home = alloc_temp(&type_i64());
                add_gc_ptr_slot(home);
                VReg cp = emit_gc_alloc_obj(8, cell_refs, &type_i64(), home, f.params[i].loc);
                ThinInstr& stp = emit(ThinOp::StoreFrame, 0, cp, 0, f.params[i].loc);
                stp.meta.frame_off = off; stp.meta.type = &type_i64(); stp.meta.width = 8;
                add_gc_ptr_slot(off);
                LoweredValue saved_v = load_scalar_local(init_save, pt, f.params[i].loc);
                VReg cp2 = new_vreg(&type_i64());
                ThinInstr& lcp = emit(ThinOp::LoadFrame, cp2, 0, 0, f.params[i].loc);
                lcp.meta.frame_off = off; lcp.meta.type = &type_i64(); lcp.meta.width = 8;
                Place cp_place;
                cp_place.kind = Place::Addr; cp_place.off = 0; cp_place.ty = pt; cp_place.addr = cp2;
                store_place(cp_place, saved_v, f.params[i].loc);
                emit_zero_gc_slot(home, f.params[i].loc);
                byref_cell_locals.insert(f.params[i].name);
            }
        }

        // --- lower the body ---
        lower_block(f.body);

        // Implicit void return if the current block falls through.
        if (cur_block().term.kind == TermKind::None) {
            if (f.ret && !f.ret->is_void()) {
                // A non-void body that runs off its end (sema's exhaustive-match rule
                // trusts an enum value to be one of its variants, which arithmetic can
                // break) has no value to return: trap instead of returning an unset one. The
                // trap carries the function's location so every backend reports the same site.
                set_term_trap(uint8_t(TrapReason::MissingReturn), f.loc);
            } else {
            // run remaining cleanups through depth 0, unwind any active try
            // handlers, then return void
            emit_cleanups_to(0, f.loc);
            emit_catch_unwind(0, f.loc);
            set_term_return(0);
            }
        }

        // GA-LANG-01: unwind-pad landing blocks, emitted after the body so every
        // defer site's locals_at_decl has been captured.
        for (size_t pi = 0; pi < pending_pads.size(); ++pi) {
            PendingPad p = std::move(pending_pads[pi]);
            enter_block(p.bb);
            const Loc ploc = f.loc;
            {
                ThinInstr& ce = emit(ThinOp::CatchEntry, 0, 0, 0, ploc);
                ce.meta.frame_off = unwind_slot(); ce.meta.field_off = unwind_tag_slot();
                ce.meta.data_temp_off = unwind_payload_slot();
                ce.meta.type = &type_i64(); ce.meta.width = 8;
            }
            active_try_depth = p.depth;
            if (p.repush) {
                ThinInstr& tc = emit(ThinOp::TryCatch, 0, 0, 0, ploc);
                tc.meta.slot = int32_t(p.bb);
                tc.meta.frame_off = unwind_slot(); tc.meta.type = &type_i64(); tc.meta.width = 8;
                ++active_try_depth;
            }
            auto saved_byref = byref_cell_locals;
            byref_cell_locals = p.byref;
            for (auto it = p.sites.rbegin(); it != p.sites.rend(); ++it)
                if (defer_sites[*it].lowered) emit_defer_site(*it, ploc);
            byref_cell_locals = std::move(saved_byref);
            if (p.repush) {
                ThinInstr& pop = emit(ThinOp::CatchCleanup, 0, 0, 0, ploc);
                pop.imm.i = 1; pop.meta.type = &type_i64(); pop.meta.width = 8;
            }
            VReg v = new_vreg(&type_i64());
            emit_unwind_frame(ThinOp::LoadFrame, v, 0, ploc);
            VReg tag = new_vreg(&type_i64());
            {
                ThinInstr& lt = emit(ThinOp::LoadFrame, tag, 0, 0, ploc);
                lt.meta.frame_off = unwind_tag_slot(); lt.meta.type = &type_i64(); lt.meta.width = 8;
            }
            ThinInstr& th = emit(ThinOp::Throw, 0, v, tag, ploc);
            th.meta.frame_off = unwind_payload_slot(); th.meta.len = 0;
            th.meta.type = &type_i64(); th.meta.width = 8;
            set_term_trap(uint8_t(TrapReason::None));
            stmt_gc_temps.clear();
        }
        active_try_depth = 0;

        // Defensive fallback: if any expression lowering hit the unhandled-node
        // default in lower_expr (a future Expr type, or an EnumAccessExpr that
        // escaped the sema pre-pass), it set non_serializable mid-lowering with
        // a poison return value. Bail to the tree-walker rather than emit IR
        // containing a silent zero/scratch value. The tree-walker's eval() has
        // its own defensive trap for the same case, so a miscompile stays loud.
        if (non_serializable) {
            out.non_serializable = true;
            out.non_serializable_reason = non_serializable_reason.empty()
                ? std::string("unhandled expression node in IR lowering; falling back to tree-walker")
                : non_serializable_reason;
            out.blocks.clear();
            return std::move(out);
        }

        // Statement scopes (see share_slots): prove every vreg stays inside the scope subtree it was made in, or lower again
        // without sharing. The check reads every def and every use, so it does not depend on how the lowering was written.
        if (share_slots && tc_scopes.size() > 1) {
            if (g_thin_lower_fault == 2) { share_violation = true; return std::move(out); }   // test control: the retry path
            auto outside = [&](VReg v, uint32_t at) {
                if (v == 0) return false;
                const uint32_t sv = scope_of_vreg(v);
                if (sv != 0 && !scope_encloses(sv, at)) return true;
                if (is_pair_type(vreg_types.get(v))) {   // the length of a slice is the next vreg
                    const uint32_t sl = scope_of_vreg(v + 1);
                    if (sl != 0 && !scope_encloses(sl, at)) return true;
                }
                return false;
            };
            for (const auto& blk : out.blocks) {
                for (const auto& in : blk.instrs) {
                    bool bad = outside(in.dst, in.tc_scope) || outside(in.src1, in.tc_scope) || outside(in.src2, in.tc_scope);
                    for (VReg a : in.args) bad = bad || outside(a, in.tc_scope);
                    if (bad) { share_violation = true; return std::move(out); }
                }
                if (outside(blk.term.cond, blk.term.tc_scope) || outside(blk.term.ret, blk.term.tc_scope)) {
                    share_violation = true; return std::move(out);
                }
            }
        }

        // ── Post-lowering vreg spill pass (the IR-emit correctness fix) ──
        // The emit's vreg-materialization model is "a VReg is either frame-backed
        // (reloadable from its frame slot) or the current rax_vreg". A producing
        // instr that leaves its dst in rax but does NOT spill to a frame slot is
        // only reloadable while rax_vreg still points at it — once any later instr
        // (e.g. the LHS load of an outer BinExpr, or the `0` literal of an
        // if-compare) clobbers rax, the dst is GONE and load_int_vreg's best-effort
        // path silently reuses the stale rax (a wrong value). This breaks nested
        // expressions (`a + b * c`), if/while conditions on computed bools, and
        // short-circuit joins.
        //
        // Fix: give every PLAIN scalar/float intermediate-result vreg a frame
        // slot (8 bytes) so it is always reloadable. We walk the lowered blocks
        // and, for each producing instr whose dst is a plain scalar/float (NOT a
        // slice — slice vregs use dst+1 and 16-byte slots handled at their own
        // emit sites; NOT a struct — structs are frame slots not vregs; NOT
        // already frame-backed — LoadFrame/ConstInt-with-frame_off/etc. keep
        // their existing slot), assign a fresh 8-byte frame slot in meta.frame_off.
        // Then recompute frame_size so the prologue reserves room for the spill
        // slots. This makes the emit spill every intermediate result and reload
        // it on use — value-equivalent (the tree-walker computes the same value
        // inline in rax; spilling+reloading just makes it durable across rax
        // clobbers). NOT byte-identical (the Stage-A contract is value-equiv).
        //
        // Scope is deliberately conservative: only plain scalar/float results
        // (ConstInt/ConstFloat/ConstBool, Move, int arith, float arith, Cmp,
        // Cast, scalar-returning calls). Slice/struct/address producers keep
        // their existing frame handling (slice dsts use dst+1; addresses are
        // consumed immediately by a following load/store). Spill slots go BELOW
        // the arg-temps area (which sits at -(locals_area+8) ..
        // -(locals_area+8+arg_temps_area)), so they never collide with a named
        // local, a temp, or an arg temp. Base = next_local_off + arg_temps_area;
        // each spill slot grows downward from there.
        //
        // gap 2j (aggregate_global): use the ACTUAL post-lowering next_local_off
        // (not the pre-computed locals_area) as the base. locals_area is sized
        // upfront from count_*_temps_block, but a few ad-hoc frame temps are
        // allocated DURING lowering via alloc_local and are NOT counted there —
        // notably the __gld$N 16-byte slot for a global slice/lambda Ident load
        // (lower_expr's Ident case). With locals_area, the first spill slot
        // could land on an ad-hoc temp's word (e.g. the __gld$ len half at
        // tmp+8), so a later scalar spill overwrote the len and a slice bounds
        // check read idx==len and trapped (SIGILL). Basing on next_local_off
        // (which every alloc_local grows) places spill slots BELOW every actually-
        // allocated local/temp, eliminating the collision. When no ad-hoc temps
        // exist next_local_off == locals_area, so this is byte-identical to the
        // prior formula for every function that already worked.
        // Frame-extent arithmetic in int64 + checked against MAX_FRAME_SIZE
        // (then checked-cast to int32 for the spill offsets / frame_size) so a
        // pathological spill-slot count overflows loudly instead of wrapping
        // spill_top to a small value (which would make `slot` point into the
        // locals/arg-temps region, corrupting them). For normal functions the
        // values are identical to the old int32 arithmetic.
        int64_t spill_base = int64_t(next_local_off) + int64_t(arg_temps_area);
        int64_t spill_top = spill_base;
        // Assign spill slots per-VREG (not per-instr): a vreg defined in multiple
        // blocks (a join — ternary/short-circuit result) MUST share one frame
        // slot across all its defs, or load_int_vreg would read the wrong slot at
        // the join. Map each dst vreg to its slot the first time we see it; reuse
        // the same slot for every subsequent def of that vreg.
        VregMap<int32_t, 0> vreg_spill_slot;   // 0 = none (a slot is below the frame base)
        auto is_plain_scalar_dst = [&](const ThinInstr& in) -> bool {
            if (in.dst == 0) return false;
            if (in.meta.frame_off != 0) return false;  // already frame-backed
            switch (in.op) {
            case ThinOp::ConstInt: case ThinOp::ConstFloat: case ThinOp::ConstBool:
            case ThinOp::Move:
            case ThinOp::Add: case ThinOp::Sub: case ThinOp::Mul: case ThinOp::Div:
            case ThinOp::Mod: case ThinOp::And: case ThinOp::Or: case ThinOp::Xor:
            case ThinOp::Shl: case ThinOp::Shr: case ThinOp::Neg: case ThinOp::Not:
            case ThinOp::BitNot:
            case ThinOp::FAdd: case ThinOp::FSub: case ThinOp::FMul: case ThinOp::FDiv:
            case ThinOp::FMod:
            case ThinOp::Cmp: case ThinOp::Cast:
                // exclude slice/lambda-typed results (R11: a lambda Move given
                // an 8-byte slot had BOTH words stored there by the emitters,
                // overwriting the neighbouring slot):
                if (is_pair_type(in.meta.type)) return false;
                return true;
            case ThinOp::LoadFrame:
                // computed-address loads (src1 != 0, e.g. array element reads)
                // need a spill slot for the result so regalloc doesn't lose it.
                // Ordinary frame loads (src1 == 0) already have meta.frame_off.
                // Pair (slice/lambda) results get a 16-byte home below (R11/R15).
                if (in.src1 != 0 && !is_pair_type(in.meta.type)) return true;
                return false;
            case ThinOp::LoadGlobal:
                // A global load leaves its result in rax/x9 (NOT frame-backed by
                // default). If a subsequent instr clobbers rax/x9 before the
                // global value is consumed (e.g. `trace = trace * 10 + v` loads
                // the global trace, then loads the local v — the second load
                // clobbers rax/x9 and the global is lost), the consumer reads a
                // stale register. Frame-back the result so the emit spills it
                // (both emit_x64's record_dst and emit_arm64's LoadGlobal honor
                // meta.frame_off). Exclude slice/lambda (16-byte {ptr,len}, use
                // dst+1 + their own pin_slice_dst path, NOT an 8-byte scalar slot).
                if (in.meta.type && (in.meta.type->is_slice || in.meta.type->is_lambda)) return false;
                return true;
            case ThinOp::CallNative: case ThinOp::CallScript:
            case ThinOp::CallIndirect: case ThinOp::CallCrossModule:
                // scalar/float returns + OPAQUE HANDLE returns (e.g. `string` =
                // Prim::I64 with struct_name="string", an opaque host handle NOT
                // a registered struct-by-value). Exclude slice (16-byte {ptr,len}),
                // REGISTERED struct-by-value (in ctx.structs — those use the
                // hidden-ptr / multi-word path, not an 8-byte scalar slot), and
                // void. plan_MACOS_ARM64.md Phase 6e: this fixed chained string
                // concat (a + b + c) — the intermediate `+` overload returns a
                // string handle that wasn't frame-backed, so the 2nd `+` read a
                // stale register.
                if (in.ret_type && !in.ret_type->is_slice && !in.ret_type->is_lambda &&
                    !in.ret_type->is_void() && in.ret_type->array_len == 0) {
                    if (in.ret_type->struct_name.empty()) return true;  // scalar/float
                    // opaque handle (string, etc.): NOT a by-value struct (F32)
                    if (!is_struct_value_type(in.ret_type, ctx.structs))
                        return true;
                }
                return false;
            default:
                return false;
            }
        };
        // R15 (K4 / GC): a slice/lambda-returning call and a computed-address
        // pair load leave {w0,w1} in registers only; give the result a 16-byte
        // lowering home (meta.frame_off) so no emitter-private home is needed.
        // A lambda's env word is a precise-GC root (the arm64 emitter's own
        // homes are not in gc_ptr_frame_offs).
        auto pair_home_type = [&](const ThinInstr& in) -> const Type* {
            if (in.dst == 0 || in.meta.frame_off != 0) return nullptr;
            switch (in.op) {
            case ThinOp::CallNative: case ThinOp::CallScript:
            case ThinOp::CallIndirect: case ThinOp::CallCrossModule:
                return (is_pair_type(in.ret_type) && !is_registered_struct_ty(in.ret_type))
                    ? in.ret_type : nullptr;
            case ThinOp::LoadFrame:
                return (in.src1 != 0 && is_pair_type(in.meta.type)) ? in.meta.type : nullptr;
            default:
                return nullptr;
            }
        };
        std::unordered_map<VReg, int32_t> vreg_pair_slot;
        std::unordered_map<VReg, int32_t> gc_vreg_clear_slot;
        // Homes of vregs made inside a statement scope: laid out below, after the homes of all other vregs (a scope's extent
        // is its own homes plus the largest of its nested scopes).
        const bool layered = share_slots && tc_scopes.size() > 1;
        struct Deferred { size_t bi, ii; VReg v; };
        std::vector<Deferred> deferred;
        std::unordered_map<VReg, int32_t> deferred_size;   // vreg -> bytes
        for (size_t bi = 0; bi < out.blocks.size(); ++bi) {
            auto& blk = out.blocks[bi];
            for (size_t ii = 0; ii < blk.instrs.size(); ++ii) {
                auto& in = blk.instrs[ii];
                if (layered && scope_of_vreg(in.dst) != 0) {
                    int32_t sz = 0;
                    if (pair_home_type(in)) sz = 16;
                    else if (is_plain_scalar_dst(in)) sz = 8;
                    if (sz) {
                        auto [it, inserted] = deferred_size.emplace(in.dst, sz);
                        if (g_thin_lower_fault == 4 && inserted) {   // test control: simulate conflicting home width
                            it->second = (sz == 16) ? 8 : 16;
                            inserted = false;
                        }
                        if (!inserted && it->second != sz) {
                            share_violation = true;
                            return std::move(out);
                        }
                        deferred.push_back({bi, ii, in.dst});
                        continue;
                    }
                }
                if (const Type* pt = pair_home_type(in)) {
                    auto it = vreg_pair_slot.find(in.dst);
                    int32_t slot;
                    if (it == vreg_pair_slot.end()) {
                        spill_top += 16;
                        int32_t slot32 = 0;
                        if (!checked_frame_cast(spill_top, slot32)) {
                            fail("stack frame exceeds supported maximum (pair home overflow)");
                            continue;
                        }
                        slot = -slot32;
                        vreg_pair_slot[in.dst] = slot;
                        if (pt->is_lambda) {
                            add_gc_ptr_slot(slot + 8);
                            gc_vreg_clear_slot[in.dst] = slot + 8;
                        }
                    } else {
                        slot = it->second;
                    }
                    in.meta.frame_off = slot;
                    continue;
                }
                if (is_plain_scalar_dst(in)) {
                    int32_t slot = vreg_spill_slot.get(in.dst);
                    if (slot == 0) {
                        spill_top += 8;
                        int32_t slot32 = 0;
                        if (!checked_frame_cast(spill_top, slot32)) {
                            fail("stack frame exceeds supported maximum (spill slot overflow)");
                            in.meta.frame_off = 0;  // poison; non_serializable bails below
                            continue;
                        }
                        slot = -slot32;
                        vreg_spill_slot.set(in.dst, slot);
                    }   // else: the same slot for every definition of this vreg
                    in.meta.frame_off = slot;
                    if (ctx.use_gc_env) {
                        const Type* dt = vreg_types.get(in.dst);
                        if (!dt) dt = (in.op == ThinOp::CallNative || in.op == ThinOp::CallScript ||
                                       in.op == ThinOp::CallIndirect || in.op == ThinOp::CallCrossModule)
                                      ? in.ret_type : in.meta.type;
                        if (dt && dt->is_gc_ref) {
                            add_gc_ptr_slot(slot);
                            gc_vreg_clear_slot[in.dst] = slot;
                        }
                    }
                }
            }
        }
        if (!deferred.empty()) {
            std::vector<int64_t> own(tc_scopes.size(), 0), start(tc_scopes.size(), 0), cursor(tc_scopes.size(), 0);
            for (const auto& kv : deferred_size) own[scope_of_vreg(kv.first)] += kv.second;
            const int64_t scoped_base = spill_top;
            int64_t top_max = scoped_base;
            for (size_t sc = 1; sc < tc_scopes.size(); ++sc) {
                const uint32_t par = tc_scopes[sc].parent;   // a parent always has a smaller id
                start[sc] = par == 0 ? scoped_base : (g_thin_lower_fault == 1 ? start[par] : start[par] + own[par]);
                top_max = std::max(top_max, start[sc] + own[sc]);
            }
            std::unordered_map<VReg, int32_t> slot_of;
            for (const auto& d : deferred) {
                auto it = slot_of.find(d.v);
                if (it == slot_of.end()) {
                    const uint32_t sc = scope_of_vreg(d.v);
                    const int32_t sz = deferred_size[d.v];
                    cursor[sc] += sz;
                    int32_t slot32 = 0;
                    if (!checked_frame_cast(start[sc] + cursor[sc], slot32)) {
                        fail("stack frame exceeds supported maximum (spill slot overflow)");
                        out.blocks[d.bi].instrs[d.ii].meta.frame_off = 0;
                        continue;
                    }
                    it = slot_of.emplace(d.v, -slot32).first;
                }
                out.blocks[d.bi].instrs[d.ii].meta.frame_off = it->second;
            }
            spill_top = top_max;
            for (const auto& ps : poison_sites) {   // test control 3
                auto it = slot_of.find(ps.v);
                if (it == slot_of.end() || (ps.word == 1 && deferred_size[ps.v] != 16)) continue;
                out.blocks[ps.bi].instrs[ps.ii].meta.frame_off = it->second + ps.word * 8;
            }
        }
        if (share_slots && tc_scopes.size() > 1) {
            g_thin_lower_shared_fns.fetch_add(1, std::memory_order_relaxed);
            g_thin_lower_scopes.fetch_add(tc_scopes.size() - 1, std::memory_order_relaxed);
        }
        out.frame.spill_base = int32_t(spill_base);
        for (const auto& si : tc_scopes) out.frame.tc_scope_parent.push_back(si.parent);
        // Precise GC liveness: clear single-block GC-rooted VReg spill slots
        // right after their last use so dead expression temporaries never pin
        // unreachable objects across a mid-function `gc_collect()`.
        if (ctx.use_gc_env && !gc_vreg_clear_slot.empty()) {
            std::unordered_map<VReg, int> def_blk;
            std::unordered_map<VReg, bool> multi_blk;
            auto note_blk = [&](VReg v, int bi) {
                if (v == 0) return;
                VReg key = gc_vreg_clear_slot.count(v) ? v
                         : (v > 0 && gc_vreg_clear_slot.count(v - 1) ? v - 1 : 0);
                if (key == 0) return;
                auto it = def_blk.find(key);
                if (it == def_blk.end()) def_blk[key] = bi;
                else if (it->second != bi) multi_blk[key] = true;
            };
            for (int bi = 0; bi < int(out.blocks.size()); ++bi) {
                const auto& blk = out.blocks[bi];
                for (const auto& in : blk.instrs) {
                    note_blk(in.dst, bi);
                    if (!(in.op == ThinOp::CopyBytes && in.meta.base_kind == AbsFixup::GlobalsBase))
                        note_blk(in.src1, bi);
                    note_blk(in.src2, bi);
                    for (VReg a : in.args) note_blk(a, bi);
                }
                if (blk.term.cond != 0) multi_blk[blk.term.cond] = true;
                if (blk.term.ret != 0) {
                    multi_blk[blk.term.ret] = true;
                    if (blk.term.ret > 0) multi_blk[blk.term.ret - 1] = true;
                }
            }
            for (int bi = 0; bi < int(out.blocks.size()); ++bi) {
                auto& blk = out.blocks[bi];
                std::unordered_map<VReg, size_t> last_pos;
                auto touch = [&](VReg v, size_t idx) {
                    if (v == 0) return;
                    VReg key = gc_vreg_clear_slot.count(v) ? v
                             : (v > 0 && gc_vreg_clear_slot.count(v - 1) ? v - 1 : 0);
                    if (key == 0 || multi_blk[key]) return;
                    auto it = def_blk.find(key);
                    if (it != def_blk.end() && it->second == bi) last_pos[key] = idx;
                };
                for (size_t i = 0; i < blk.instrs.size(); ++i) {
                    const auto& in = blk.instrs[i];
                    touch(in.dst, i);
                    if (!(in.op == ThinOp::CopyBytes && in.meta.base_kind == AbsFixup::GlobalsBase))
                        touch(in.src1, i);
                    touch(in.src2, i);
                    for (VReg a : in.args) touch(a, i);
                }
                if (last_pos.empty()) continue;
                std::unordered_map<size_t, std::vector<int32_t>> clears_at;
                for (const auto& kv : last_pos) {
                    clears_at[kv.second].push_back(gc_vreg_clear_slot.at(kv.first));
                }
                std::vector<ThinInstr> rebuilt;
                rebuilt.reserve(blk.instrs.size() + last_pos.size() * 2);
                for (size_t i = 0; i < blk.instrs.size(); ++i) {
                    Loc iloc = blk.instrs[i].loc;
                    rebuilt.push_back(std::move(blk.instrs[i]));
                    auto cit = clears_at.find(i);
                    if (cit != clears_at.end()) {
                        for (int32_t off : cit->second) {
                            VReg zv = new_vreg(&type_i64());
                            ThinInstr ci;
                            ci.op = ThinOp::ConstInt; ci.dst = zv; ci.loc = iloc;
                            ci.imm.i = 0; ci.meta.type = &type_i64(); ci.meta.width = 8;
                            rebuilt.push_back(std::move(ci));
                            ThinInstr st;
                            st.op = ThinOp::StoreFrame; st.src1 = zv; st.loc = iloc;
                            st.meta.frame_off = off; st.meta.type = &type_i64(); st.meta.width = 8;
                            rebuilt.push_back(std::move(st));
                        }
                    }
                }
                blk.instrs = std::move(rebuilt);
            }
        }
        // Always reconcile the frame size with the ACTUAL post-lowering extent
        // (next_local_off + arg_temps_area + spill slots). The pre-computed
        // frame_size (round16(locals_area + arg_temps_area + 16)) does NOT
        // account for ad-hoc alloc_local temps grown during body lowering (e.g.
        // the __gld$N global-slice/lambda load slot), so without this a function
        // that allocates such a temp but needs NO scalar spill slots would get a
        // frame too small to hold it. Taking the max keeps the prior size when
        // it is already large enough (no behavior change for functions that
        // already worked) and grows it only when an ad-hoc temp + the spill
        // region exceed the pre-computed estimate.
        int64_t needed64 = spill_top + 16;  // spill_top = next_local_off + arg_temps_area + spill_slots
        int32_t needed = 0;
        if (!checked_frame_cast(needed64, needed)) {
            fail("stack frame exceeds supported maximum (spill area overflow)");
        } else if (needed > frame_size) {
            frame_size = round16(needed);
            out.frame.frame_size = frame_size;
        }
        // R3: the emitters add value homes BELOW the lowered frame — 16 bytes
        // for every MakeSlice result and every pair (slice/lambda) result the
        // lowering left without a home. Count those known homes against the
        // cap too, so the emitted frame (not just the lowered one) stays under
        // THIN_MAX_FRAME_BYTES on the default path. (Emitter-private homes and
        // pass/mutation bytes are bounded by the emitters' own final check.)
        int64_t emitter_homes = 0;
        for (const auto& blk : out.blocks) {
            for (const auto& in : blk.instrs) {
                if (in.dst == 0) continue;
                if (in.op == ThinOp::MakeSlice) { emitter_homes += 16; continue; }
                if (in.meta.frame_off != 0) continue;
                const bool call = in.op == ThinOp::CallNative || in.op == ThinOp::CallScript ||
                                  in.op == ThinOp::CallIndirect || in.op == ThinOp::CallCrossModule;
                const Type* rt = call ? in.ret_type : in.meta.type;
                if (is_pair_type(rt) && !(call && is_registered_struct_ty(rt))) emitter_homes += 16;
            }
        }
        if (int64_t(frame_size) + emitter_homes > MAX_LOWERED_FRAME_BYTES)
            fail("stack frame of " + std::to_string(int64_t(frame_size) + emitter_homes) +
                 " bytes exceeds the " + std::to_string(MAX_LOWERED_FRAME_BYTES) +
                 "-byte limit for one function (locals + compiler temporaries + slice "
                 "value homes); split the function");
        if (spill_top > spill_base) {
            int32_t spill_top32 = 0;
            if (checked_frame_cast(spill_top, spill_top32))
                out.frame.next_local_off = spill_top32;
        }

        // R1 / R4 backstop: a final structural sweep over the lowered IR. Any
        // operand-less value op (would read VReg 0: a stale register), branch
        // on VReg 0, or frame access at a non-negative x29/rbp offset (the
        // saved FP/LR and the caller's frame) is a lowering bug: refuse the
        // function instead of emitting it. The default arm64 path runs no IR
        // validator, so this is the last check before native code.
        if (!non_serializable) validate_lowered_ir();

        // A failure found after the first bail (spill overflow, frame cap)
        // must also discard the IR, or compile_impl_ would still emit it.
        if (non_serializable) {
            out.non_serializable = true;
            out.non_serializable_reason = non_serializable_reason.empty()
                ? std::string("IR lowering failed") : non_serializable_reason;
            out.blocks.clear();
            return std::move(out);
        }
        // F-struct (blob v4): capture the transitive closure of every by-value
        // struct layout referenced by this function so IR serialization,
        // validation, regalloc, and .em load-time re-emit have exact ABI
        // layouts without needing the frontend Program.
        if (ctx.structs && !ctx.structs->empty()) {
            std::unordered_set<std::string> seen;
            std::vector<std::string> names;
            std::array<const Type*, 64> before{};   // types looked at lately (most instructions name one of a few): their closure is in `names`
            std::function<void(const Type*)> collect_ty = [&](const Type* t) {
                if (!t) return;
                const Type*& b = before[(reinterpret_cast<uintptr_t>(t) >> 4) % before.size()];
                if (b == t) return;
                b = t;
                if (t->elem) collect_ty(t->elem.get());
                if (t->prim == Prim::Void && !t->struct_name.empty() &&
                    !t->is_slice && !t->is_lambda && !t->is_fn_handle && t->array_len == 0) {
                    auto sit = ctx.structs->find(t->struct_name);
                    if (sit != ctx.structs->end() && seen.insert(t->struct_name).second) {
                        names.push_back(t->struct_name);
                        for (const auto& fn : sit->second.field_names) {
                            auto fit = sit->second.fields.find(fn);
                            if (fit != sit->second.fields.end()) collect_ty(fit->second.ty);
                        }
                    }
                }
            };
            collect_ty(out.ret_type);
            for (const auto& p : out.frame.params) collect_ty(p.ty);
            for (const auto& blk : out.blocks) {
                for (const auto& in : blk.instrs) {
                    collect_ty(in.meta.type);
                    collect_ty(in.ret_type);
                    for (const Type* at : in.arg_types) collect_ty(at);
                }
            }
            std::sort(names.begin(), names.end());
            out.struct_layouts.reserve(names.size());
            for (const auto& sname : names) {
                const StructLayout& sl = ctx.structs->at(sname);
                ThinStructLayout tsl;
                tsl.name = sname;
                tsl.size = sl.size;
                tsl.alignment = sl.alignment;
                tsl.fields.reserve(sl.field_names.size());
                for (const auto& fn : sl.field_names) {
                    auto fit = sl.fields.find(fn);
                    if (fit == sl.fields.end()) continue;
                    tsl.fields.push_back({fn, fit->second.offset, fit->second.ty});
                }
                out.struct_layouts.push_back(std::move(tsl));
            }
        }
        out.non_serializable = non_serializable;
        out.non_serializable_reason = non_serializable_reason;
        return std::move(out);   // a member: without the move here and above the whole function would be copied
    }
};

// ─────────────── store_value_to_frame (mirrors CG::store_value_to_memory) ───────────────
void ThinLowerer::store_value_to_frame(const Expr& value, const Type* t, int32_t dst_off, Loc loc) {
    safety::DepthGuard guard(lower_depth, MAX_COMPILE_DEPTH, "thin_lower::store_value_to_frame");
    if (is_by_value_aggregate(t)) {
        if (auto* call = ast_as<const CallExpr*>(&value)) {
            if (is_by_value_aggregate(call->ty) && !call->elided) {
                lower_call(*call, dst_off, 0, loc);  // write straight through the hidden ptr
                return;
            }
        }
    }
    if (is_registered_struct_ty(t)) {
        const StructLayout& layout = ctx.structs->at(t->struct_name);
        if (auto* lit = ast_as<const StructLit*>(&value)) {
            if (layout.is_payload_enum) {
                // GA-LANG-13: zero entire tagged union so unused payload bytes
                // are deterministic, write tag at +0, then store payload fields.
                zero_frame_bytes(dst_off, layout.size, value.loc);
                const PayloadVariantLayout* vl = layout.find_variant(lit->type_name);
                if (!vl) {
                    fail("unknown payload enum variant '" + lit->type_name + "'");
                    return;
                }
                const Type* tag_ty = layout.fields.at("__tag").ty;
                VReg tv = new_vreg(tag_ty);
                ThinInstr& ti = emit(ThinOp::ConstInt, tv, 0, 0, value.loc);
                ti.imm.i = vl->tag; ti.meta.type = tag_ty; ti.meta.width = layout.tag_size;
                ThinInstr& st = emit(ThinOp::StoreFrame, 0, tv, 0, value.loc);
                st.meta.frame_off = dst_off; st.meta.type = tag_ty;
                st.meta.width = layout.tag_size; st.meta.field_off = 1;  // exact width
                for (const auto& kv : lit->fields) {
                    const PayloadVariantFieldLayout* vf = vl->find_field(kv.first);
                    if (vf)
                        store_value_to_frame(*kv.second, vf->ty,
                                             dst_off + layout.payload_off + vf->rel_offset,
                                             kv.second->loc);
                }
                return;
            }
            // GA-LANG-17: zero padding bytes for aligned (@layout(c) / host) structs
            // so padding is deterministic and never leaks stale stack bytes.
            if (layout.alignment > 1)
                zero_frame_bytes(dst_off, layout.size, value.loc);
            for (const auto& kv : lit->fields) {
                auto fit = layout.fields.find(kv.first);
                if (fit != layout.fields.end())
                    store_value_to_frame(*kv.second, fit->second.ty, dst_off + fit->second.offset, kv.second->loc);
            }
            return;
        }
    }
    if (t && t->array_len > 0) {
        if (auto* al = ast_as<const ArrayLit*>(&value)) {
            if (al->repeat) fail("internal: repeat array literal reached lowering");
            const Type* et = t->elem.get();
            const int32_t esz = value_bytes(et, ctx.structs);
            if (!et || al->elements.size() != size_t(t->array_len)) {
                fail("fixed-array literal element count does not match its type");
                return;
            }
            for (size_t i = 0; i < al->elements.size(); ++i)
                store_value_to_frame(*al->elements[i], et, dst_off + int32_t(i) * esz, al->elements[i]->loc);
            return;
        }
    }
    if (is_by_value_aggregate(t)) {
        if (auto* te = ast_as<const TernaryExpr*>(&value)) {
            LoweredValue cond = lower_expr(*te->cond);
            VReg zero = new_vreg(te->cond->ty);
            ThinInstr& z = emit(ThinOp::ConstInt, zero, 0, 0, loc);
            z.imm.i = 0; z.meta.type = te->cond->ty; z.meta.width = value_bytes(te->cond->ty, ctx.structs);
            VReg cbool = new_vreg(&type_bool());
            ThinInstr& cb = emit(ThinOp::Cmp, cbool, cond.vreg, zero, loc);
            cb.meta.cmp = 0; cb.meta.type = te->cond->ty; cb.meta.width = value_bytes(te->cond->ty, ctx.structs);
            cb.meta.is_unsigned = (te->cond->ty && te->cond->ty->is_uint()) ? 1 : 0;
            uint32_t then_bb = new_block(), else_bb = new_block(), end_bb = new_block();
            set_term_branch(cbool, else_bb, then_bb);  // cond==0 -> else, else then
            enter_block(then_bb);
            store_value_to_frame(*te->then_e, t, dst_off, loc);
            if (cur_block().term.kind == TermKind::None) set_term_jmp(end_bb);
            enter_block(else_bb);
            store_value_to_frame(*te->else_e, t, dst_off, loc);
            if (cur_block().term.kind == TermKind::None) set_term_jmp(end_bb);
            enter_block(end_bb);
            return;
        }
        // Write a place (local, global, field or element) straight into
        // dst_off instead of materializing an intermediate temp first. Taken
        // for granted: nothing the value reads lies in dst_off. Every caller
        // keeps it by passing bytes no name stands for yet: a temp it has just
        // acquired, or the place of a `let` whose name is bound afterwards
        // (an assignment goes through a temp). A literal is written field by
        // field for the same reason; a throw in between leaves a place behind
        // that nobody can name. In a loop a `let` gets the same bytes again:
        // a view that outlived the block of the round before sees them change.
        const bool is_place_node = ast_as<const Ident*>(&value) ||
                                   ast_as<const FieldExpr*>(&value) ||
                                   ast_as<const IndexExpr*>(&value);
        if (is_place_node) {
            Place p;
            if (resolve_place(value, p, /*durable=*/false, /*for_store=*/false)) {
                const int32_t len = value_bytes(t, ctx.structs);
                if (p.kind == Place::Global) {
                    copy_global_frame(dst_off, p.off, len, loc);
                    return;
                }
                if (p.kind == Place::Frame) {
                    if (p.off != dst_off) copy_frame_frame(dst_off, p.off, len, loc);
                    return;
                }
                if (p.kind == Place::Addr) {
                    VReg a = p.durable ? p.addr : durable_addr(p.addr, loc);
                    copy_addr_to_frame(a, p.off, dst_off, len, loc);
                    return;
                }
            }
            if (non_serializable || lowering_failed) return;
            if (!ast_as<const Ident*>(&value)) {
                fail("unsupported element/field access shape");
                return;
            }
        }
        // K3: any other by-value aggregate source (e.g. a same-type cast or a
        // lambda capture) lowers to an Aggregate frame value; copy its full
        // byte size. Never the 8-byte scalar path, never a silent no-op that
        // leaves the destination uninitialized.
        LoweredValue v = lower_expr(value);
        if (!agg_ok(v)) {
            fail("aggregate initializer/argument shape is not supported");
            return;
        }
        if (v.frame_off != dst_off) {
            copy_frame_frame(dst_off, v.frame_off, value_bytes(t, ctx.structs), loc);
            release_value_temp(v.frame_off);  // RC30: copied out
        }
        return;
    }
    LoweredValue lv = lower_expr(value);
    if (is_pair_type(t)) {
        if (lv.kind != LoweredValue::Slice || lv.vreg == 0) {
            fail("slice/lambda initializer has no lowering");
            return;
        }
        store_scalar_local(lv, dst_off, loc);  // {ptr,len} / {slot,env}
        return;
    }
    // Packed aggregate interior: store exactly the destination's width
    // (K3 / F54 / F56), taken from the destination type for integers.
    LoweredValue sv = lv;
    if (t && !t->is_float() && !(lv.ty && lv.ty->is_float())) sv.ty = t;
    store_scalar_local(sv, dst_off, loc, /*exact_width=*/true);
}

// ─────────────── places (K3 / K2 / F13 / F79) ───────────────
bool ThinLowerer::resolve_place(const Expr& e, Place& p, bool durable, bool for_store) {
    safety::DepthGuard guard(lower_depth, MAX_COMPILE_DEPTH, "thin_lower::resolve_place");
    const Loc loc = e.loc;
    if (auto* id = ast_as<const Ident*>(&e)) {
        // Lambda captures live behind the env pointer and are scalars (v1);
        // the Ident read/store paths handle them. Not an addressable place.
        // A local declared in the lambda body shadows a capture (R10 / F28).
        if (compiling_lambda && lambda_captures.count(id->name) && !locals.count(id->name)) return false;
        auto it = locals.find(id->name);
        if (it != locals.end()) {
            const Type* ty = local_type_of(id->name, e.ty);
            if (ctx.use_gc_env && byref_cell_locals.count(id->name)) {
                VReg cp = new_vreg(&type_i64());
                ThinInstr& ld = emit(ThinOp::LoadFrame, cp, 0, 0, loc);
                ld.meta.frame_off = it->second; ld.meta.type = &type_i64(); ld.meta.width = 8;
                p = Place{}; p.kind = Place::Addr; p.off = 0; p.ty = ty;
                p.addr = durable ? durable_addr(cp, loc, /*is_gc_root=*/true) : cp;
                p.owner = p.addr;
                p.durable = durable;
                return true;
            }
            p = Place{}; p.kind = Place::Frame; p.off = it->second;
            p.ty = ty;
            return true;
        }
        int32_t goff = 0; const Type* gt = nullptr;
        if (resolve_global(id->name, goff, gt)) {
            p = Place{}; p.kind = Place::Global; p.off = goff; p.ty = gt ? gt : e.ty;
            return true;
        }
        return false;
    }
    if (auto* d = ast_as<const DerefExpr*>(&e)) {
        LoweredValue ov = lower_expr(*d->operand);
        if (ov.kind != LoweredValue::Scalar || ov.vreg == 0) return false;
        VReg ptr = durable ? durable_addr(ov.vreg, loc, /*is_gc_root=*/true) : ov.vreg;
        emit_gc_deref_check(ptr, loc);
        p = Place{}; p.kind = Place::Addr; p.off = 0; p.ty = d->ty;
        p.addr = ptr; p.owner = ptr; p.durable = durable;
        return true;
    }
    if (auto* fl = ast_as<const FieldExpr*>(&e)) {
        if (fl->is_len) return false;   // `.len` is a value, never a place
        Place b;
        if (fl->base && fl->base->ty && fl->base->ty->is_gc_ref && fl->base->ty->elem) {
            LoweredValue bv = lower_expr(*fl->base);
            if (bv.kind != LoweredValue::Scalar || bv.vreg == 0) return false;
            VReg ptr = durable ? durable_addr(bv.vreg, loc, /*is_gc_root=*/true) : bv.vreg;
            emit_gc_deref_check(ptr, loc);
            b = Place{}; b.kind = Place::Addr; b.off = 0; b.ty = fl->base->ty->elem.get();
            b.addr = ptr; b.owner = ptr; b.durable = durable;
        } else if (!resolve_place(*fl->base, b, durable, for_store)) {
            if (non_serializable) return false;
            // R6: a store through an rvalue struct base has no storage to
            // write (sema checks only the outermost lvalue node).
            if (for_store) return false;
            // A by-value struct rvalue (a ternary, a same-type cast, ...):
            // materialize it into a frame temp and address the field there.
            LoweredValue v = lower_expr(*fl->base);
            if (!agg_ok(v)) return false;
            b = Place{}; b.kind = Place::Frame; b.off = v.frame_off; b.ty = v.ty; b.embedded = true;
        }
        if (!b.ty || !is_registered_struct_ty(b.ty)) return false;
        const StructLayout& layout = ctx.structs->at(b.ty->struct_name);
        auto fit = layout.fields.find(fl->field);
        if (fit == layout.fields.end()) return false;
        p = b;
        p.off = b.off + fit->second.offset;
        p.ty = fit->second.ty;
        p.embedded = true;
        return true;
    }
    if (auto* ix = ast_as<const IndexExpr*>(&e)) {
        // GA-LANG-14: view-index fast path. `arr[..hi][i]` on a fixed array needs no {ptr,len} slice at
        // all: check hi <=u N, then i <u hi (both on the SAME hi value), and address the array element
        // directly. Bounded-list element access `c[i]` desugars to exactly this shape.
        if (auto* vw = ast_as<const ViewExpr*>(ix->base.get());
            vw && !vw->lo && vw->hi && vw->base && vw->base->ty && !vw->base->ty->is_slice &&
            vw->base->ty->array_len > 0 && vw->base->ty->elem && vw->hi->ty && vw->hi->ty->is_int() &&
            !vw->bounds_proven) {
            Place fb;
            if (!resolve_place(*vw->base, fb, /*durable=*/true, for_store) || !fb.ty ||
                fb.ty->array_len == 0 || !fb.ty->elem) return false;
            const Type* felem = fb.ty->elem.get();
            const int32_t fwidth = value_bytes(felem, ctx.structs);
            LoweredValue hv = lower_expr(*vw->hi);   // scalar vregs are frame-spilled, so hv survives the index
            if (hv.kind != LoweredValue::Scalar || hv.vreg == 0) { fail("view bound did not lower"); return false; }
            emit_bounds_check(hv.vreg, 0, int64_t(fb.ty->array_len) + 1, loc);   // hi <=u N
            LoweredValue fidx = lower_expr(*ix->index);
            if (fidx.kind != LoweredValue::Scalar || fidx.vreg == 0) return false;
            emit_bounds_check(fidx.vreg, hv.vreg, 0, loc);                       // i <u hi
            VReg fbase = 0;
            if (fb.kind == Place::Addr) {
                fbase = fb.addr;
                if (fb.off != 0) {
                    fbase = new_vreg(&type_i64());
                    ThinInstr& ad = emit(ThinOp::Add, fbase, fb.addr, 0, loc);
                    ad.imm.i = fb.off; ad.meta.type = &type_i64(); ad.meta.width = 8;
                }
            }
            VReg faddr = new_vreg(&type_i64());
            ThinInstr& fia = emit(ThinOp::IndexAddr, faddr, fbase, fidx.vreg, loc);
            fia.meta.width = fwidth; fia.meta.type = felem;
            if (fbase != 0) fia.meta.frame_off = 0;
            else if (fb.kind == Place::Global) { fia.meta.base_kind = AbsFixup::GlobalsBase; fia.meta.addend = uint32_t(fb.off); }
            else fia.meta.frame_off = fb.off;
            p = Place{}; p.kind = Place::Addr; p.off = 0; p.ty = felem; p.embedded = true;
            p.addr = durable ? durable_addr(faddr, loc) : faddr;
            p.owner = (fb.kind == Place::Addr) ? fb.owner : 0;
            p.durable = durable;
            return true;
        }
        Place b;
        // A slice base aliases its storage, so it need not be addressable
        // itself (`f()[i] = v`, `h.s[i] = v`); a fixed-array base must be.
        const bool base_is_slice = ix->base->ty && ix->base->ty->is_slice;
        bool have_b = resolve_place(*ix->base, b, /*durable=*/true, for_store && !base_is_slice);
        if (!have_b && non_serializable) return false;
        const Type* bt = (have_b && b.ty) ? b.ty : ix->base->ty;
        if (!bt || !bt->elem || !(bt->is_slice || bt->array_len > 0)) return false;
        const Type* elem = bt->elem.get();
        const int32_t width = value_bytes(elem, ctx.structs);
        LoweredValue sv{};
        if (bt->is_slice) {
            // slice base: its {ptr,len} pair, homed so the index evaluation
            // below cannot clobber it.
            sv = have_b ? read_place(b, loc) : lower_expr(*ix->base);
            sv = home_slice(sv, loc);
            if (sv.kind != LoweredValue::Slice || sv.vreg == 0) return false;
        } else if (!have_b) {
            if (for_store) return false;  // R6: no storage behind an rvalue array
            // fixed-array rvalue: materialize, then index the temp
            LoweredValue v = lower_expr(*ix->base);
            if (!agg_ok(v)) return false;
            b = Place{}; b.kind = Place::Frame; b.off = v.frame_off; b.ty = v.ty; b.embedded = true;
        }
        // R10 / F6 (defence in depth): a fixed-array access whose bounds check
        // sema elided uses sema's EXACT folded value as the index, so the
        // address is the one sema range-checked even if the lowered index
        // expression evaluated differently (a narrow-typed fold). The folded
        // expression is side-effect free (literals / unary / binary only).
        const bool const_idx = !bt->is_slice && ix->index_is_const &&
                               ix->index_const_value >= 0 &&
                               ix->index_const_value < int64_t(bt->array_len);
        LoweredValue idx;
        if (const_idx) {
            VReg cv = new_vreg(&type_i64());
            ThinInstr& ci = emit(ThinOp::ConstInt, cv, 0, 0, loc);
            ci.imm.i = ix->index_const_value; ci.meta.type = &type_i64(); ci.meta.width = 8;
            idx = { LoweredValue::Scalar, cv, 0, &type_i64() };
        } else {
            idx = lower_expr(*ix->index);
        }
        if (idx.kind != LoweredValue::Scalar || idx.vreg == 0) return false;
        if (bt->is_slice) emit_bounds_check(idx.vreg, sv.vreg + 1, 0, loc);
        else if (!const_idx) emit_bounds_check(idx.vreg, 0, int64_t(bt->array_len), loc);
        // element address = base + idx*width
        VReg base_vreg = 0;
        if (bt->is_slice) {
            base_vreg = sv.vreg;
        } else if (b.kind == Place::Addr) {
            base_vreg = b.addr;
            if (b.off != 0) {
                base_vreg = new_vreg(&type_i64());
                ThinInstr& ad = emit(ThinOp::Add, base_vreg, b.addr, 0, loc);
                ad.imm.i = b.off; ad.meta.type = &type_i64(); ad.meta.width = 8;
            }
        }
        VReg addr = new_vreg(&type_i64());
        ThinInstr& ia = emit(ThinOp::IndexAddr, addr, base_vreg, idx.vreg, loc);
        ia.meta.width = width; ia.meta.type = elem;
        if (base_vreg != 0) {
            ia.meta.frame_off = 0;
        } else if (b.kind == Place::Global) {
            ia.meta.base_kind = AbsFixup::GlobalsBase; ia.meta.addend = uint32_t(b.off);
        } else {
            ia.meta.frame_off = b.off;  // local fixed-array base
        }
        p = Place{}; p.kind = Place::Addr; p.off = 0; p.ty = elem; p.embedded = true;
        p.addr = durable ? durable_addr(addr, loc) : addr;
        p.owner = (!bt->is_slice && b.kind == Place::Addr) ? b.owner : 0;
        p.durable = durable;
        return true;
    }
    return false;
}

LoweredValue ThinLowerer::read_place(const Place& p, Loc loc) {
    const Type* t = p.ty;
    if (!t || p.kind == Place::None) { fail("read of an unresolved place"); return {}; }
    if (p.kind == Place::Frame) {
        if (is_by_value_aggregate(t)) return { LoweredValue::Aggregate, 0, p.off, t };
        return load_scalar_local(p.off, t, loc);
    }
    if (p.kind == Place::Global) {
        if (is_by_value_aggregate(t)) return global_aggregate_value(p.off, t, loc);
        if (is_pair_type(t)) {
            int32_t tmp = alloc_temp(t);
            if (t->is_slice && !p.embedded) {
                // K2: a TOP-LEVEL slice global stores word0 base-relative; the
                // slice-typed LoadGlobal adds globals_base back.
                VReg sv = new_slice_vregs(t);
                ThinInstr& lg = emit(ThinOp::LoadGlobal, sv, 0, 0, loc);
                lg.meta.base_kind = AbsFixup::GlobalsBase; lg.meta.addend = uint32_t(p.off);
                lg.meta.type = t; lg.meta.width = 8;
                ThinInstr& ss = emit(ThinOp::StoreFrame, 0, sv, 0, loc);
                ss.meta.frame_off = tmp; ss.meta.type = t; ss.meta.width = 8;
            } else {
                // A lambda global, and (K2) any slice/lambda pair EMBEDDED in
                // a global aggregate: two plain absolute words, no rebase.
                for (int w = 0; w < 2; ++w) {
                    VReg wv = new_vreg(&type_i64());
                    ThinInstr& lg = emit(ThinOp::LoadGlobal, wv, 0, 0, loc);
                    lg.meta.base_kind = AbsFixup::GlobalsBase; lg.meta.addend = uint32_t(p.off + 8 * w);
                    lg.meta.type = &type_i64(); lg.meta.width = 8;
                    ThinInstr& ws = emit(ThinOp::StoreFrame, 0, wv, 0, loc);
                    ws.meta.frame_off = tmp + 8 * w; ws.meta.type = &type_i64(); ws.meta.width = 8;
                }
            }
            return load_scalar_local(tmp, t, loc);
        }
        VReg v = new_vreg(t);
        ThinInstr& in = emit(ThinOp::LoadGlobal, v, 0, 0, loc);
        in.meta.base_kind = AbsFixup::GlobalsBase; in.meta.addend = uint32_t(p.off);
        in.meta.type = t; in.meta.width = value_bytes(t, ctx.structs);
        if (t->is_float()) in.meta.is_f32 = (t->prim == Prim::F32) ? 1 : 0;
        return { LoweredValue::Scalar, v, 0, t };
    }
    // Addr: [p.addr + p.off]
    if (is_by_value_aggregate(t)) {
        VReg a = p.durable ? p.addr : durable_addr(p.addr, loc);
        int32_t tmp = acquire_value_temp(t);  // RC30: pooled
        copy_addr_to_frame(a, p.off, tmp, value_bytes(t, ctx.structs), loc);
        return { LoweredValue::Aggregate, 0, tmp, t };
    }
    if (is_pair_type(t)) {
        VReg sv = new_slice_vregs(t);
        ThinInstr& ld = emit(ThinOp::LoadFrame, sv, p.addr, 0, loc);
        ld.meta.field_off = p.off; ld.meta.frame_off = 0; ld.meta.type = t; ld.meta.width = 8;
        return home_slice({ LoweredValue::Slice, sv, 0, t }, loc);
    }
    VReg v = new_vreg(t);
    ThinInstr& ld = emit(ThinOp::LoadFrame, v, p.addr, 0, loc);
    ld.meta.field_off = p.off; ld.meta.frame_off = 0; ld.meta.type = t;
    ld.meta.width = value_bytes(t, ctx.structs);
    if (t->is_float()) ld.meta.is_f32 = (t->prim == Prim::F32) ? 1 : 0;
    return { LoweredValue::Scalar, v, 0, t };
}

void ThinLowerer::store_place(const Place& p, const LoweredValue& lv, Loc loc) {
    const Type* t = p.ty;
    if (!t || p.kind == Place::None) { fail("store to an unresolved place"); return; }
    if (is_by_value_aggregate(t)) {
        // K3: aggregate assignment = CopyBytes over the full byte size.
        if (!agg_ok(lv)) {
            fail("aggregate assignment from a value that is not an aggregate");
            return;
        }
        const int32_t n = value_bytes(t, ctx.structs);
        if (p.kind == Place::Frame)       copy_frame_frame(p.off, lv.frame_off, n, loc);
        else if (p.kind == Place::Global) copy_frame_global(p.off, lv.frame_off, n, loc);
        else                              copy_frame_to_addr(lv.frame_off, p.addr, p.off, n, loc);
        return;
    }
    if (is_pair_type(t)) {
        if (lv.kind != LoweredValue::Slice || lv.vreg == 0) {
            fail("slice/lambda assignment from a value with no lowering");
            return;
        }
        if (p.kind == Place::Frame) { store_scalar_local(lv, p.off, loc); return; }
        if (p.kind == Place::Global) {
            if (!p.embedded) {
                // top-level slice/lambda global: the slice StoreGlobal stores
                // word0 base-relative (K2, emitter side); lambdas verbatim.
                ThinInstr& sg = emit(ThinOp::StoreGlobal, 0, lv.vreg, 0, loc);
                sg.meta.base_kind = AbsFixup::GlobalsBase; sg.meta.addend = uint32_t(p.off);
                sg.meta.type = t; sg.meta.width = 8;
                return;
            }
            // K2: a pair embedded in a global aggregate holds ABSOLUTE words:
            // write them as two plain i64 words (no rebase).
            int32_t tmp = alloc_temp(t);
            store_scalar_local(lv, tmp, loc);
            for (int w = 0; w < 2; ++w) {
                VReg wv = new_vreg(&type_i64());
                ThinInstr& ld = emit(ThinOp::LoadFrame, wv, 0, 0, loc);
                ld.meta.frame_off = tmp + 8 * w; ld.meta.type = &type_i64(); ld.meta.width = 8;
                ThinInstr& sg = emit(ThinOp::StoreGlobal, 0, wv, 0, loc);
                sg.meta.base_kind = AbsFixup::GlobalsBase; sg.meta.addend = uint32_t(p.off + 8 * w);
                sg.meta.type = &type_i64(); sg.meta.width = 8;
            }
            return;
        }
        ThinInstr& st = emit(ThinOp::StoreAddr, 0, lv.vreg, p.addr, loc);
        st.meta.frame_off = p.off; st.meta.type = t; st.meta.width = 8;
        if (ctx.use_gc_env && t->is_lambda && p.owner != 0) emit_gc_write_barrier(p.owner, lv.vreg + 1, loc);
        return;
    }
    if (lv.kind != LoweredValue::Scalar || lv.vreg == 0) {
        fail("scalar assignment from a value with no lowering");
        return;
    }
    const bool is_f = t->is_float();
    const Type* st_ty = (is_f || (lv.ty && lv.ty->is_float())) ? (lv.ty ? lv.ty : t) : t;
    const int32_t w = value_bytes(st_ty, ctx.structs);
    if (p.kind == Place::Frame) {
        if (!p.embedded) {
            // a whole scalar local: the established 8-byte slot store
            store_scalar_local(lv, p.off, loc);
            return;
        }
        // K3 / F54: a packed field — store exactly the field's width.
        LoweredValue sv = lv; sv.ty = st_ty;
        store_scalar_local(sv, p.off, loc, /*exact_width=*/true);
        return;
    }
    if (p.kind == Place::Global) {
        ThinInstr& sg = emit(ThinOp::StoreGlobal, 0, lv.vreg, 0, loc);
        sg.meta.base_kind = AbsFixup::GlobalsBase; sg.meta.addend = uint32_t(p.off);
        sg.meta.type = st_ty; sg.meta.width = w;
        if (st_ty->is_float()) sg.meta.is_f32 = (st_ty->prim == Prim::F32) ? 1 : 0;
        return;
    }
    ThinInstr& st = emit(ThinOp::StoreAddr, 0, lv.vreg, p.addr, loc);
    st.meta.frame_off = p.off; st.meta.type = st_ty; st.meta.width = w;
    if (st_ty->is_float()) st.meta.is_f32 = (st_ty->prim == Prim::F32) ? 1 : 0;
    if (ctx.use_gc_env && t->is_gc_ref && p.owner != 0) emit_gc_write_barrier(p.owner, lv.vreg, loc);
}

// ─────────────── lower_expr (mirrors CG::eval) ───────────────
LoweredValue ThinLowerer::lower_expr(const Expr& ex) {
    safety::DepthGuard guard(lower_depth, MAX_COMPILE_DEPTH, "thin_lower::lower_expr");
    const Loc loc = ex.loc;

    if (auto* lit = ast_as<const IntLit*>(&ex)) {
        VReg v = new_vreg(ex.ty);
        ThinInstr& in = emit(ThinOp::ConstInt, v, 0, 0, loc);
        in.imm.i = lit->v; in.meta.type = ex.ty;
        in.meta.width = value_bytes(ex.ty, ctx.structs);
        return { LoweredValue::Scalar, v, 0, ex.ty };
    }
    if (auto* lit = ast_as<const FloatLit*>(&ex)) {
        VReg v = new_vreg(ex.ty);
        ThinInstr& in = emit(ThinOp::ConstFloat, v, 0, 0, loc);
        in.imm.f = lit->v; in.meta.type = ex.ty;
        in.meta.is_f32 = (ex.ty && ex.ty->prim == Prim::F32) ? 1 : (lit->is_f32 ? 1 : 0);
        in.meta.width = (in.meta.is_f32 ? 4 : 8);
        return { LoweredValue::Scalar, v, 0, ex.ty };
    }
    if (auto* lit = ast_as<const BoolLit*>(&ex)) {
        VReg v = new_vreg(ex.ty ? ex.ty : &type_bool());
        ThinInstr& in = emit(ThinOp::ConstBool, v, 0, 0, loc);
        in.imm.i = lit->v ? 1 : 0; in.meta.type = ex.ty ? ex.ty : &type_bool();
        in.meta.width = 1;
        return { LoweredValue::Scalar, v, 0, ex.ty ? ex.ty : &type_bool() };
    }
    if (ast_as<const NullLit*>(&ex)) {
        const Type* nty = ex.ty ? ex.ty : &type_i64();
        VReg v = new_vreg(nty);
        ThinInstr& in = emit(ThinOp::ConstInt, v, 0, 0, loc);
        in.imm.i = 0; in.meta.type = nty; in.meta.width = 8;
        return { LoweredValue::Scalar, v, 0, nty };
    }
    if (auto* d = ast_as<const DerefExpr*>(&ex)) {
        Place p;
        if (resolve_place(*d, p, /*durable=*/is_by_value_aggregate(d->ty), /*for_store=*/false))
            return read_place(p, loc);
        fail("cannot dereference expression");
        return { LoweredValue::Scalar, 0, 0, ex.ty };
    }
    if (auto* ne = ast_as<const NewExpr*>(&ex)) {
        const Type* aty = ne->alloc_ty.get();
        int32_t obj_size = value_bytes(aty, ctx.structs);
        if (obj_size < 1) obj_size = 8;
        std::vector<int32_t> raw_offs;
        collect_gc_ref_offsets(aty, 0, ctx.structs, raw_offs);
        std::vector<uint32_t> ref_offs;
        ref_offs.reserve(raw_offs.size());
        for (int32_t o : raw_offs) if (o >= 0) ref_offs.push_back(uint32_t(o));

        int32_t obj_off = alloc_temp(&type_i64());
        add_gc_ptr_slot(obj_off);
        stmt_gc_temps.push_back(obj_off);
        int32_t alloc_home = alloc_temp(&type_i64());
        add_gc_ptr_slot(alloc_home);
        stmt_gc_temps.push_back(alloc_home);
        VReg obj_v = emit_gc_alloc_obj(int64_t(obj_size), ref_offs, ex.ty, alloc_home, loc);
        ThinInstr& sp = emit(ThinOp::StoreFrame, 0, obj_v, 0, loc);
        sp.meta.frame_off = obj_off; sp.meta.type = ex.ty ? ex.ty : &type_i64(); sp.meta.width = 8;

        auto store_field = [&](const Expr& val, const Type* ft, int32_t foff) {
            LoweredValue lv = lower_expr(val);
            if (lv.kind == LoweredValue::Slice) lv = home_slice(lv, loc);
            VReg base = new_vreg(ex.ty ? ex.ty : &type_i64());
            ThinInstr& ld = emit(ThinOp::LoadFrame, base, 0, 0, loc);
            ld.meta.frame_off = obj_off; ld.meta.type = ex.ty ? ex.ty : &type_i64(); ld.meta.width = 8;
            Place fp;
            fp.kind = Place::Addr; fp.off = foff; fp.ty = ft; fp.addr = base; fp.durable = true; fp.embedded = true;
            store_place(fp, lv, loc);
        };

        if (is_registered_struct_ty(aty)) {
            const StructLayout& layout = ctx.structs->at(aty->struct_name);
            if (ne->is_braced) {
                for (const auto& kv : ne->fields) {
                    auto fit = layout.fields.find(kv.first);
                    if (fit != layout.fields.end() && kv.second)
                        store_field(*kv.second, fit->second.ty, fit->second.offset);
                }
            } else if (!ne->args.empty()) {
                for (size_t idx = 0; idx < ne->args.size() && idx < layout.field_names.size(); ++idx) {
                    const auto& fld = layout.fields.at(layout.field_names[idx]);
                    if (ne->args[idx]) store_field(*ne->args[idx], fld.ty, fld.offset);
                }
            }
        } else if (!ne->args.empty() && ne->args[0]) {
            store_field(*ne->args[0], aty, 0);
        }
        VReg out_v = new_vreg(ex.ty ? ex.ty : &type_i64());
        ThinInstr& out_ld = emit(ThinOp::LoadFrame, out_v, 0, 0, loc);
        out_ld.meta.frame_off = obj_off; out_ld.meta.type = ex.ty ? ex.ty : &type_i64(); out_ld.meta.width = 8;
        return { LoweredValue::Scalar, out_v, 0, ex.ty };
    }
    if (auto* lit = ast_as<const StringLit*>(&ex)) {
        return lower_string_lit(*lit, /*readonly_sink=*/false, loc);
    }
    if (auto* id = ast_as<const Ident*>(&ex)) {
        // #20 lambda capture read: if compiling a lambda fn + this name is a
        // capture, load env_ptr from [frame + lambda_env_off], then load the
        // value at [env_ptr + offset]. A by_ref capture's env slot holds a
        // POINTER to the captured variable's storage (double dereference);
        // by-value holds the value directly (single dereference). Mirrors CG
        // (codegen.cpp:2553-2580). v1: captures are scalars (int or float).
        // R10 / F28: a local (param / let) in scope shadows a capture.
        if (compiling_lambda && !locals.count(id->name)) {
            auto cit = lambda_captures.find(id->name);
            if (cit != lambda_captures.end()) {
                int32_t env_off = cit->second.offset;
                const Type* ct = cit->second.ty;
                bool by_ref = cit->second.by_ref;
                // load env_ptr from [frame + lambda_env_off] into a vreg
                VReg env_ptr = new_vreg(&type_i64());
                ThinInstr& ep = emit(ThinOp::LoadFrame, env_ptr, 0, 0, loc);
                ep.meta.frame_off = lambda_env_off; ep.meta.type = &type_i64();
                ep.meta.width = 8;
                if (ct && ct->is_float()) {
                    // float capture: emit a computed-address LoadFrame (src1 =
                    // env_ptr) into a float vreg. by-ref: double deref (load
                    // the ptr, then the float at [ptr]). by-value: single deref.
                    if (by_ref) {
                        VReg ptr = new_vreg(&type_i64());
                        ThinInstr& pp = emit(ThinOp::LoadFrame, ptr, env_ptr, 0, loc);
                        pp.meta.field_off = env_off; pp.meta.type = &type_i64();
                        pp.meta.width = 8;
                        VReg fv = new_vreg(ct);
                        ThinInstr& fv_in = emit(ThinOp::LoadFrame, fv, ptr, 0, loc);
                        fv_in.meta.field_off = 0; fv_in.meta.type = ct;
                        fv_in.meta.width = value_bytes(ct, ctx.structs);
                        fv_in.meta.is_f32 = (ct->prim == Prim::F32) ? 1 : 0;
                        return { LoweredValue::Scalar, fv, 0, ct };
                    }
                    VReg fv = new_vreg(ct);
                    ThinInstr& fv_in = emit(ThinOp::LoadFrame, fv, env_ptr, 0, loc);
                    fv_in.meta.field_off = env_off; fv_in.meta.type = ct;
                    fv_in.meta.width = value_bytes(ct, ctx.structs);
                    fv_in.meta.is_f32 = (ct->prim == Prim::F32) ? 1 : 0;
                    return { LoweredValue::Scalar, fv, 0, ct };
                }
                // int capture
                if (by_ref) {
                    VReg ptr = new_vreg(&type_i64());
                    ThinInstr& pp = emit(ThinOp::LoadFrame, ptr, env_ptr, 0, loc);
                    pp.meta.field_off = env_off; pp.meta.type = &type_i64();
                    pp.meta.width = 8;
                    VReg v = new_vreg(ct ? ct : &type_i64());
                    ThinInstr& vin = emit(ThinOp::LoadFrame, v, ptr, 0, loc);
                    vin.meta.field_off = 0; vin.meta.type = ct ? ct : &type_i64();
                    vin.meta.width = value_bytes(ct, ctx.structs);
                    return { LoweredValue::Scalar, v, 0, ct ? ct : &type_i64() };
                }
                VReg v = new_vreg(ct ? ct : &type_i64());
                ThinInstr& vin = emit(ThinOp::LoadFrame, v, env_ptr, 0, loc);
                vin.meta.field_off = env_off; vin.meta.type = ct ? ct : &type_i64();
                vin.meta.width = value_bytes(ct, ctx.structs);
                return { LoweredValue::Scalar, v, 0, ct ? ct : &type_i64() };
            }
        }
        auto it = locals.find(id->name);
        if (it != locals.end()) {
            const Type* t = local_type_of(id->name, ex.ty);
            if (ctx.use_gc_env && byref_cell_locals.count(id->name)) {
                VReg cp = new_vreg(&type_i64());
                ThinInstr& ld = emit(ThinOp::LoadFrame, cp, 0, 0, loc);
                ld.meta.frame_off = it->second; ld.meta.type = &type_i64(); ld.meta.width = 8;
                Place p; p.kind = Place::Addr; p.off = 0; p.ty = t; p.addr = cp; p.durable = true;
                return read_place(p, loc);
            }
            // K3: a struct / fixed-array local is its frame slot (consumers
            // copy value_bytes from it), never an 8-byte scalar load.
            if (is_by_value_aggregate(t)) return { LoweredValue::Aggregate, 0, it->second, t };
            return load_scalar_local(it->second, t, loc);
        }
        // global
        int32_t goff = 0; const Type* gt = nullptr;
        if (resolve_global(id->name, goff, gt)) {
            if (is_by_value_aggregate(gt)) return global_aggregate_value(goff, gt, loc);
            if (gt && gt->is_slice) {
                // slice global: 2 words {ptr,len}. The ptr is stored as a
                // RELATIVE offset within the globals block (baked at load so the
                // bytes round-trip through .em without loader fixup); the slice
                // LoadGlobal emit (both emit_x64 + emit_arm64) absolute-izes it
                // by adding globals_base, yielding {abs_ptr, len} in the slice
                // ABI regs. Spill both words into a 16-byte temp via one slice
                // StoreFrame (frame_backing both the ptr + companion-len vreg),
                // then reload the slice from the temp so any consumer (IndexAddr
                // slice base, slice arg marshal, slice return) reads durably
                // frame-backed vregs. Mirrors CG::eval's global-slice Ident
                // case (load relative ptr, add globals_base, yield {ptr,len}).
                //
                // gap 2j (aggregate_global): the prior form loaded the ptr word
                // via a SCALAR LoadGlobal (type=i64), which loads the raw
                // RELATIVE offset verbatim (NO globals_base add) — so an
                // IndexAddr slice base computed ptr+idx*width from a junk
                // near-zero address and the element load segfaulted. The slice
                // LoadGlobal path absolute-izes, fixing `s[i]` on a global slice.
                int32_t tmp = alloc_temp(gt);
                VReg sv = new_slice_vregs(gt);  // sv = ptr vreg, sv+1 = len vreg
                ThinInstr& lg = emit(ThinOp::LoadGlobal, sv, 0, 0, loc);
                lg.meta.base_kind = AbsFixup::GlobalsBase; lg.meta.addend = uint32_t(goff);
                lg.meta.type = gt; lg.meta.width = 8;
                ThinInstr& ss = emit(ThinOp::StoreFrame, 0, sv, 0, loc);
                ss.meta.frame_off = tmp; ss.meta.type = gt; ss.meta.width = 8;
                return load_scalar_local(tmp, gt, loc);
            }
            if (gt && gt->is_lambda) {
                // lambda global: 2 words {slot, env_ptr}. The env_ptr (second
                // word) is an ABSOLUTE GC heap pointer (not a relative block
                // offset like a slice ptr), rooted via the global-root
                // descriptor. Load both words into a 16-byte temp via two scalar
                // LoadGlobals (verbatim — NO globals_base add on either word),
                // then load the lambda from the temp (load_scalar_local produces
                // 2 frame-backed vregs). This avoids the slice-LoadGlobal emit
                // (which absolute-izes word0) — wrong for a lambda whose slot is
                // a raw value, not a relative ptr.
                int32_t tmp = alloc_temp(gt);
                VReg w0 = new_vreg(&type_i64());
                ThinInstr& p = emit(ThinOp::LoadGlobal, w0, 0, 0, loc);
                p.meta.base_kind = AbsFixup::GlobalsBase; p.meta.addend = uint32_t(goff);
                p.meta.type = &type_i64(); p.meta.width = 8;
                ThinInstr& ps = emit(ThinOp::StoreFrame, 0, w0, 0, loc);
                ps.meta.frame_off = tmp; ps.meta.type = &type_i64(); ps.meta.width = 8;
                VReg w1 = new_vreg(&type_i64());
                ThinInstr& l = emit(ThinOp::LoadGlobal, w1, 0, 0, loc);
                l.meta.base_kind = AbsFixup::GlobalsBase; l.meta.addend = uint32_t(goff + 8);
                l.meta.type = &type_i64(); l.meta.width = 8;
                ThinInstr& ls = emit(ThinOp::StoreFrame, 0, w1, 0, loc);
                ls.meta.frame_off = tmp + 8; ls.meta.type = &type_i64(); ls.meta.width = 8;
                return load_scalar_local(tmp, gt, loc);
            }
            VReg v = new_vreg(gt);
            ThinInstr& in = emit(ThinOp::LoadGlobal, v, 0, 0, loc);
            in.meta.base_kind = AbsFixup::GlobalsBase; in.meta.addend = uint32_t(goff);
            in.meta.type = gt; in.meta.width = value_bytes(gt, ctx.structs);
            if (gt && gt->is_float()) in.meta.is_f32 = (gt->prim == Prim::F32) ? 1 : 0;
            return { LoweredValue::Scalar, v, 0, gt };
        }
        // unresolved ident: fail closed (VReg 0 would read a stale register)
        fail("unresolved identifier '" + id->name + "'");
        return { LoweredValue::Scalar, 0, 0, ex.ty };
    }
    if (auto* b = ast_as<const BinExpr*>(&ex)) {
        // operator-overload dispatch -> CallNative
        if (b->is_overload && b->overload->fn) {
            // F97: overload natives take two i64 HANDLES (BindingBuilder::
            // add_overload). A script by-value struct/array whose name matches
            // an overload type (e.g. `struct vec3`) would hand the native raw
            // struct words / receive a "struct" return through a hidden
            // pointer the native never writes: type confusion. Fail closed.
            if (is_by_value_aggregate(b->lhs->ty) || is_by_value_aggregate(b->rhs->ty) ||
                is_registered_struct_ty(&b->overload->ret)) {
                fail("operator overload '" + b->overload->name + "' applied to a by-value "
                     "struct/array operand (overload natives take i64 handles)");
                return { LoweredValue::Scalar, 0, 0, ex.ty };
            }
            LoweredValue lhs = lower_expr(*b->lhs);
            LoweredValue rhs = lower_expr(*b->rhs);
            ThinInstr in;
            in.op = ThinOp::CallNative;
            in.loc = loc;
            const Type* ret_ty = &b->overload->ret;
            in.ret_type = ret_ty;
            // result vreg up front
            if (ret_ty && ret_ty->is_slice) {
                in.dst = new_slice_vregs(ret_ty); in.meta.type = ret_ty;
            } else if (ret_ty && is_registered_struct_ty(ret_ty)) {
                // struct return via hidden ptr: dest = temp (word-0 sentinel)
                int32_t temp_off = alloc_struct_temp(ret_ty);
                in.args.push_back(0);
                in.arg_frame_offs.push_back(temp_off);
                in.arg_types.push_back(ret_ty);
                in.dst = 0; in.meta.type = ret_ty;
            } else if (!ret_ty || ret_ty->is_void()) {
                in.dst = 0;
            } else {
                in.dst = new_vreg(ret_ty); in.meta.type = ret_ty; in.meta.width = value_bytes(ret_ty, ctx.structs);
                if (ret_ty->is_float()) in.meta.is_f32 = (ret_ty->prim == Prim::F32) ? 1 : 0;
            }
            // args: lhs, rhs (struct operands are bare Idents -> struct-by-value via frame sentinel)
            auto add_arg = [&](const LoweredValue& lv, const Type* aty) {
                if (lv.kind == LoweredValue::Aggregate) {
                    if (!agg_ok(lv)) { fail("overload operand aggregate has no frame slot"); return; }
                    in.args.push_back(0);
                    in.arg_frame_offs.push_back(lv.frame_off);
                    in.arg_types.push_back(aty);
                } else if (lv.kind == LoweredValue::Slice) {
                    in.args.push_back(lv.vreg); in.arg_frame_offs.push_back(-1); in.arg_types.push_back(aty);
                    in.args.push_back(lv.vreg + 1); in.arg_frame_offs.push_back(-1); in.arg_types.push_back(&type_i64());
                } else {
                    in.args.push_back(lv.vreg); in.arg_frame_offs.push_back(-1); in.arg_types.push_back(aty);
                }
            };
            add_arg(lhs, b->lhs->ty);
            add_arg(rhs, b->rhs->ty);
            in.meta.native_name = b->overload->name;
            in.native_fn = b->overload->fn;
            // Stamp the BINDING signature from the canonical NativeSig (looked
            // up by the overload name), NOT the AST operand types. The .em
            // native-binding signature is checked against the live NativeSig at
            // load time (em_loader.cpp signature mismatch), and the NativeSig
            // params can differ from the AST operand types — e.g. a `string`
            // handle operand is `i64`+struct_name "string" in the AST but plain
            // `i64` (no struct_name) in the overload's NativeSig params
            // (BindingBuilder::add_overload uses bind_prim(I64)). Mirrors the
            // tree-walker (codegen.cpp emit_counted_named_native ->
            // &sig->params). The args[]/arg_frame_offs[] (placement words) are
            // untouched; arg_types now carries one canonical entry per logical
            // param, which emit's placement loop consumes via the is_slice ++i /
            // struct-sentinel paths. Skipped for struct-by-ptr returns (the
            // hidden dest occupies args[0]/arg_types[0]; that ABI-experimental
            // overload shape is not shipped through .em IR).
            if (!is_registered_struct_ty(ret_ty)) {
                if (const NativeSig* osig = native_named(b->overload->name)) {
                    in.arg_types.clear();
                    for (const Type& p : osig->params) in.arg_types.push_back(&p);
                }
            }
            emit_depth_check(loc);
            // F97: read everything the result needs BEFORE the move (the old
            // code indexed the moved-from in.arg_frame_offs -> null deref).
            const VReg res_dst = in.dst;
            const int32_t res_off = in.arg_frame_offs.empty() ? 0 : in.arg_frame_offs[0];
            { in.tc_scope = cur_scope; cur_block().instrs.push_back(std::move(in)); }
            if (ret_ty && ret_ty->is_slice)         return home_slice({ LoweredValue::Slice, res_dst, 0, ret_ty }, loc);
            if (ret_ty && is_registered_struct_ty(ret_ty)) return { LoweredValue::Aggregate, 0, res_off, ret_ty };
            if (!ret_ty || ret_ty->is_void())       return { LoweredValue::Scalar, 0, 0, ret_ty };
            return { LoweredValue::Scalar, res_dst, 0, ret_ty };
        }
        // R4: a by-value struct / fixed array has no register form (K3); the
        // compare/arith paths below would read VReg 0 (WASM: every `==` was
        // "equal"). Comparing aggregates is not supported: fail closed.
        if (is_by_value_aggregate(b->lhs->ty) || is_by_value_aggregate(b->rhs->ty)) {
            fail("comparison/arithmetic on by-value struct or fixed-array values is not supported");
            return { LoweredValue::Scalar, 0, 0, ex.ty };
        }
        const Type* lt = b->lhs->ty;
        bool is_cmp = (b->op >= BinExpr::Op::Eq && b->op <= BinExpr::Op::Ge);
        // const fold: IntLit+IntLit for Add/Sub/Mul/And/Or/Xor/Shl/Shr
        if (auto* li = ast_as<const IntLit*>(b->lhs.get())) {
            if (auto* ri = ast_as<const IntLit*>(b->rhs.get())) {
                bool folded = true; int64_t result = 0;
                switch (b->op) {
                case BinExpr::Op::Add: result = bit_cast_i64(uint64_t(li->v) + uint64_t(ri->v)); break;
                case BinExpr::Op::Sub: result = bit_cast_i64(uint64_t(li->v) - uint64_t(ri->v)); break;
                case BinExpr::Op::Mul: result = bit_cast_i64(uint64_t(li->v) * uint64_t(ri->v)); break;
                case BinExpr::Op::And: result = li->v & ri->v; break;
                case BinExpr::Op::Or:  result = li->v | ri->v; break;
                case BinExpr::Op::Xor: result = li->v ^ ri->v; break;
                case BinExpr::Op::Shl: result = bit_cast_i64(uint64_t(li->v) << (ri->v & 63)); break;
                case BinExpr::Op::Shr: {
                    int sh = int(ri->v & 63);
                    uint64_t ur = uint64_t(li->v) >> sh;
                    if (sh != 0 && li->v < 0) ur |= ~((1ULL << (64 - sh)) - 1);
                    result = bit_cast_i64(ur);
                    break;
                }
                default: folded = false; break;
                }
                // D2: an overflowing signed literal op is NOT folded under --debug;
                // it is lowered as guard + op so it traps at run time.
                if (folded && ctx.checked_arith && lt && lt->is_checked_signed() &&
                    (b->op == BinExpr::Op::Add || b->op == BinExpr::Op::Sub ||
                     b->op == BinExpr::Op::Mul) &&
                    checked::signed_overflows(
                        b->op == BinExpr::Op::Add ? checked::Op::Add
                        : b->op == BinExpr::Op::Sub ? checked::Op::Sub : checked::Op::Mul,
                        li->v, ri->v, value_bytes(lt, ctx.structs) * 8))
                    folded = false;
                if (folded) {
                    VReg v = new_vreg(lt);
                    ThinInstr& in = emit(ThinOp::ConstInt, v, 0, 0, loc);
                    in.imm.i = result; in.meta.type = lt;
                    in.meta.width = value_bytes(lt, ctx.structs);
                    if (!is_cmp) {} // normalize width is encoded in meta.width
                    return { LoweredValue::Scalar, v, 0, lt };
                }
            }
        }
        bool is_logical = (b->op == BinExpr::Op::LAnd || b->op == BinExpr::Op::LOr);
        bool is_float = lt && lt->is_float();

        if (is_logical) {
            // short-circuit via Branch (mirrors the tree-walker), result 0/1 in a shared vreg.
            LoweredValue lhs = lower_expr(*b->lhs);
            VReg zero = new_vreg(lt);
            ThinInstr& z = emit(ThinOp::ConstInt, zero, 0, 0, loc); z.imm.i = 0; z.meta.type = lt; z.meta.width = value_bytes(lt, ctx.structs);
            VReg cond = new_vreg(&type_bool());
            ThinInstr& c = emit(ThinOp::Cmp, cond, lhs.vreg, zero, loc);
            c.meta.cmp = 0; c.meta.type = lt; c.meta.width = value_bytes(lt, ctx.structs);
            c.meta.is_unsigned = (lt && lt->is_uint()) ? 1 : 0;  // cond = (lhs == 0)
            uint32_t rhs_bb = new_block();
            uint32_t false_bb = new_block();
            uint32_t true_bb = new_block();
            uint32_t end_bb = new_block();
            // LAnd: lhs==0 -> false; else rhs. LOr: lhs==0 -> rhs; else true.
            if (b->op == BinExpr::Op::LAnd) set_term_branch(cond, false_bb, rhs_bb);
            else                             set_term_branch(cond, rhs_bb, true_bb);
            VReg res = new_vreg(&type_bool());
            // The result vreg `res` is defined in BOTH false_bb (=0) and true_bb
            // (=1) and consumed in the join block end_bb. A join-block vreg MUST
            // be frame-backed: the emit's in-rax model is unsound across a join
            // (an intervening instr in end_bb — e.g. the `0` literal for an
            // `if (res)` compare — clobbers rax before res is reloaded, and with
            // no frame slot load_int_vreg can only best-effort trust rax). So
            // spill res to a dedicated bool frame temp (counted in the frame plan
            // by count_logical_temps_block) and set meta.frame_off on both defs;
            // the emit stores each def to the slot and load_int_vreg reloads it.
            int32_t res_off = alloc_struct_temp(&type_bool());
            // rhs_bb: lower rhs; cond2 = (rhs==0). Both: eq0 -> false, else true.
            enter_block(rhs_bb);
            {
                LoweredValue rhs = lower_expr(*b->rhs);
                VReg zero2 = new_vreg(lt);
                ThinInstr& z2 = emit(ThinOp::ConstInt, zero2, 0, 0, loc); z2.imm.i = 0; z2.meta.type = lt; z2.meta.width = value_bytes(lt, ctx.structs);
                VReg cond2 = new_vreg(&type_bool());
                ThinInstr& c2 = emit(ThinOp::Cmp, cond2, rhs.vreg, zero2, loc);
                c2.meta.cmp = 0; c2.meta.type = lt; c2.meta.width = value_bytes(lt, ctx.structs);
                c2.meta.is_unsigned = (lt && lt->is_uint()) ? 1 : 0;
                set_term_branch(cond2, false_bb, true_bb);
            }
            // false_bb: res = 0 -> end  (frame-backed: store to res_off)
            enter_block(false_bb);
            { ThinInstr& ci = emit(ThinOp::ConstInt, res, 0, 0, loc); ci.imm.i = 0; ci.meta.type = &type_bool(); ci.meta.width = 1; ci.meta.frame_off = res_off; }
            set_term_jmp(end_bb);
            // true_bb: res = 1 -> end  (frame-backed: store to res_off)
            enter_block(true_bb);
            { ThinInstr& ci = emit(ThinOp::ConstInt, res, 0, 0, loc); ci.imm.i = 1; ci.meta.type = &type_bool(); ci.meta.width = 1; ci.meta.frame_off = res_off; }
            set_term_jmp(end_bb);
            // end_bb: continue (res is frame-backed; load_int_vreg reloads it)
            enter_block(end_bb);
            return { LoweredValue::Scalar, res, 0, &type_bool() };
        }

        if (is_float) {
            bool f64 = lt->prim == Prim::F64;
            LoweredValue lhs = lower_expr(*b->lhs);
            LoweredValue rhs = lower_expr(*b->rhs);
            if (is_cmp) {
                VReg res = new_vreg(&type_bool());
                ThinInstr& in = emit(ThinOp::Cmp, res, lhs.vreg, rhs.vreg, loc);
                in.meta.cmp = uint8_t(int(b->op) - int(BinExpr::Op::Eq));
                in.meta.type = lt; in.meta.is_f32 = f64 ? 0 : 1; in.meta.width = f64 ? 8 : 4;
                return { LoweredValue::Scalar, res, 0, &type_bool() };
            }
            ThinOp op = ThinOp::FAdd;
            switch (b->op) {
            case BinExpr::Op::Add: op = ThinOp::FAdd; break;
            case BinExpr::Op::Sub: op = ThinOp::FSub; break;
            case BinExpr::Op::Mul: op = ThinOp::FMul; break;
            case BinExpr::Op::Div: op = ThinOp::FDiv; break;
            case BinExpr::Op::Mod: op = ThinOp::FMod; break;
            default: break;
            }
            VReg res = new_vreg(lt);
            ThinInstr& in = emit(op, res, lhs.vreg, rhs.vreg, loc);
            in.meta.type = lt; in.meta.is_f32 = f64 ? 0 : 1; in.meta.width = f64 ? 8 : 4;
            return { LoweredValue::Scalar, res, 0, lt };
        }

        // Integer path
        // If the RHS is an IntLit, use the IMMEDIATE form (src2=0 + imm.i) —
        // the emit's int binop + cmp both have an imm-form path that bakes the
        // literal directly into the op (op rax, imm32 / cmp rax, imm32), avoiding
        // a separate ConstInt vreg for the RHS. This matters for the emit's
        // vreg-materialization model: a ConstInt RHS vreg is NOT frame-backed, so
        // reloading it after the LHS load clobbers rax would fail (load_int_vreg's
        // best-effort path would reuse the stale LHS in rax). The imm form sidesteps
        // the reload entirely. (The general intermediate-result spill is a
        // separate concern; this fix covers the common literal-operand case.)
        auto* rhs_lit = ast_as<const IntLit*>(b->rhs.get());
        bool rhs_is_imm = rhs_lit && !is_float;
        LoweredValue lhs = lower_expr(*b->lhs);
        int32_t lhs_snap = 0;
        if (!rhs_is_imm) {
            FrameRanges later;
            collect_local_writes(*b->rhs, later);
            if (needs_root_snapshot(lhs, later)) lhs_snap = snapshot_store(lhs, loc);
        }
        LoweredValue rhs = rhs_is_imm ? LoweredValue{} : lower_expr(*b->rhs);
        if (lhs_snap != 0) lhs = load_scalar_local(lhs_snap, lhs.ty, loc);
        if (is_cmp) {
            VReg res = new_vreg(&type_bool());
            ThinInstr& in = emit(ThinOp::Cmp, res, lhs.vreg, rhs_is_imm ? 0 : rhs.vreg, loc);
            if (rhs_is_imm) in.imm.i = rhs_lit->v;
            in.meta.cmp = uint8_t(int(b->op) - int(BinExpr::Op::Eq));
            in.meta.type = lt; in.meta.width = value_bytes(lt, ctx.structs);
            in.meta.is_unsigned = (lt && lt->is_uint()) ? 1 : 0;
            return { LoweredValue::Scalar, res, 0, &type_bool() };
        }
        bool is_div = (b->op == BinExpr::Op::Div || b->op == BinExpr::Op::Mod);
        bool is_unsigned = lt && lt->is_uint();
        if (is_div && !is_unsigned) {
            // signed div/mod: overflow check first (mirrors emit_integer_divmod)
            emit_div_overflow_check(lhs.vreg, rhs_is_imm ? 0 : rhs.vreg,
                                    rhs_is_imm ? rhs_lit->v : 0, lt, loc);
        }
        ThinOp op = ThinOp::Add;
        switch (b->op) {
        case BinExpr::Op::Add: op = ThinOp::Add; break;
        case BinExpr::Op::Sub: op = ThinOp::Sub; break;
        case BinExpr::Op::Mul: op = ThinOp::Mul; break;
        case BinExpr::Op::Div: op = ThinOp::Div; break;
        case BinExpr::Op::Mod: op = ThinOp::Mod; break;
        case BinExpr::Op::And: op = ThinOp::And; break;
        case BinExpr::Op::Or:  op = ThinOp::Or;  break;
        case BinExpr::Op::Xor: op = ThinOp::Xor; break;
        case BinExpr::Op::Shl: op = ThinOp::Shl; break;
        case BinExpr::Op::Shr: op = ThinOp::Shr; break;
        default: break;
        }
        if (op == ThinOp::Add || op == ThinOp::Sub || op == ThinOp::Mul)
            emit_int_overflow_check(op == ThinOp::Add ? checked::Op::Add
                                    : op == ThinOp::Sub ? checked::Op::Sub : checked::Op::Mul,
                                    lhs.vreg, rhs_is_imm ? 0 : rhs.vreg,
                                    rhs_is_imm ? rhs_lit->v : 0, lt, loc);
        VReg res = new_vreg(lt);
        ThinInstr& in = emit(op, res, lhs.vreg, rhs_is_imm ? 0 : rhs.vreg, loc);
        if (rhs_is_imm) in.imm.i = rhs_lit->v;
        in.meta.type = lt; in.meta.width = value_bytes(lt, ctx.structs);
        in.meta.is_unsigned = is_unsigned ? 1 : 0;
        return { LoweredValue::Scalar, res, 0, lt };
    }
    // #20 lambda expression: materialize the env (a frame temp / GC heap
    // region holding the captured values copied from the enclosing scope) +
    // emit the 16-byte lambda value {slot, env_ptr} as 2 consecutive vregs
    // (the slice ABI: vreg=slot, vreg+1=env_ptr). Two env backends, mirroring
    // the tree-walker (codegen.cpp:2252-2470):
    //   * stack (default): a compiler-hidden frame temp of env_size bytes at
    //     [frame+env_off]; env_ptr = the address of that region. v1 limitation:
    //     the lambda must not outlive this frame (the env_ptr is a stack addr).
    //   * GC heap (ctx.use_gc_env): __ember_gc_alloc_env(env_size) returns a
    //     heap env ptr pinned by ext_gc; captures copy into [ptr+offset];
    //     env_ptr = the heap ptr (so the lambda CAN outlive this frame). The
    //     env_ptr frame slot is registered as a GC root (add_gc_ptr_slot).
    // By-ref capture (`fn[&x]`): the env slot holds the ADDRESS of the captured
    // variable's storage (so the lambda sees post-capture mutations + writes
    // mutate the original). By-value: the env slot holds a copy.
    if (auto* le = ast_as<const LambdaExpr*>(&ex)) {
        const bool gc_env = ctx.use_gc_env && le->env_size > 0;
        const Type* lty = ex.ty ? ex.ty : &type_i64();
        int32_t env_off = 0;      // stack path: env bytes at [frame+env_off]
        int32_t envptr_off = 0;   // gc path: 8-byte slot holding the heap env ptr

        // ---- materialize the env (only when there are captures) ----
        if (gc_env) {
            // Reserve an 8-byte frame slot to hold the heap env ptr returned by
            // __ember_gc_alloc_env (the env itself lives on the GC heap).
            envptr_off = alloc_temp(&type_i64());
            // Precise GC: envptr_off holds the heap env pointer (a GC object
            // pointer) for this lambda's whole frame lifetime. Record it so the
            // collector marks it as a root while the frame is live.
            add_gc_ptr_slot(envptr_off);
            stmt_gc_temps.push_back(envptr_off);
            int32_t env_ptr_slot = alloc_temp(&type_i64());
            add_gc_ptr_slot(env_ptr_slot);
            stmt_gc_temps.push_back(env_ptr_slot);
            VReg env_ptr = 0;
            if (!le->env_ref_offsets.empty()) {
                env_ptr = emit_gc_alloc_obj(int64_t(le->env_size), le->env_ref_offsets,
                                            &type_i64(), env_ptr_slot, loc);
            } else {
                const NativeSig* gsig = native_named("__ember_gc_alloc_env");
                env_ptr = new_vreg(&type_i64());
                ThinInstr in;
                in.op = ThinOp::CallNative;
                in.loc = loc;
                in.dst = env_ptr;
                VReg sz = new_vreg(&type_i64());
                ThinInstr& sz_in = emit(ThinOp::ConstInt, sz, 0, 0, loc);
                sz_in.imm.i = int64_t(le->env_size); sz_in.meta.type = &type_i64(); sz_in.meta.width = 8;
                in.args.push_back(sz);
                in.arg_frame_offs.push_back(-1);
                in.arg_types.push_back(&type_i64());
                in.meta.native_name = "__ember_gc_alloc_env";
                in.native_fn = gsig ? gsig->fn_ptr : nullptr;
                in.ret_type = &type_i64();
                in.meta.type = &type_i64(); in.meta.width = 8;
                in.meta.frame_off = env_ptr_slot;
                emit_depth_check(loc);
                { in.tc_scope = cur_scope; cur_block().instrs.push_back(std::move(in)); }
            }
            // spill env_ptr to its frame slot immediately (further capture
            // loads clobber volatile regs).
            ThinInstr& sp = emit(ThinOp::StoreFrame, 0, env_ptr, 0, loc);
            sp.meta.frame_off = envptr_off; sp.meta.type = &type_i64(); sp.meta.width = 8;
            // copy each capture from its enclosing scope into [envptr + offset]
            for (size_t i = 0; i < le->captures.size(); ++i) {
                int32_t coff = le->capture_offsets[i];
                const std::string& cname = le->captures[i];
                const Type* ct = le->capture_types[i].get();
                const bool inner_by_ref = i < le->capture_by_ref.size() && le->capture_by_ref[i];
                auto cit = locals.find(cname);
                if (cit != locals.end()) {
                    int32_t loff = cit->second;
                    const bool is_cell = byref_cell_locals.count(cname) > 0;
                    if (inner_by_ref) {
                        if (is_cell) {
                            VReg cp = new_vreg(&type_i64());
                            ThinInstr& cpl = emit(ThinOp::LoadFrame, cp, 0, 0, loc);
                            cpl.meta.frame_off = loff; cpl.meta.type = &type_i64(); cpl.meta.width = 8;
                            VReg ep2 = new_vreg(&type_i64());
                            ThinInstr& epl = emit(ThinOp::LoadFrame, ep2, 0, 0, loc);
                            epl.meta.frame_off = envptr_off; epl.meta.type = &type_i64(); epl.meta.width = 8;
                            ThinInstr& s = emit(ThinOp::StoreAddr, 0, cp, ep2, loc);
                            s.meta.frame_off = coff; s.meta.type = &type_i64(); s.meta.width = 8;
                            emit_gc_write_barrier(ep2, cp, loc);
                        } else {
                            int32_t addr_spill = alloc_temp(&type_i64());
                            VReg addr = new_vreg(&type_i64());
                            ThinInstr& a = emit(ThinOp::FieldAddr, addr, 0, 0, loc);
                            a.meta.frame_off = 0; a.meta.field_off = loff;
                            a.meta.type = &type_i64(); a.meta.width = 8;
                            ThinInstr& as = emit(ThinOp::StoreFrame, 0, addr, 0, loc);
                            as.meta.frame_off = addr_spill; as.meta.type = &type_i64(); as.meta.width = 8;
                            VReg ep2 = new_vreg(&type_i64());
                            ThinInstr& epl = emit(ThinOp::LoadFrame, ep2, 0, 0, loc);
                            epl.meta.frame_off = envptr_off; epl.meta.type = &type_i64(); epl.meta.width = 8;
                            ThinInstr& s = emit(ThinOp::StoreAddr, 0, addr, ep2, loc);
                            s.meta.frame_off = coff; s.meta.type = &type_i64(); s.meta.width = 8;
                        }
                    } else if (ct && ct->is_float()) {
                        VReg fv = new_vreg(ct);
                        if (is_cell) {
                            VReg cp = new_vreg(&type_i64());
                            ThinInstr& cpl = emit(ThinOp::LoadFrame, cp, 0, 0, loc);
                            cpl.meta.frame_off = loff; cpl.meta.type = &type_i64(); cpl.meta.width = 8;
                            ThinInstr& fl = emit(ThinOp::LoadFrame, fv, cp, 0, loc);
                            fl.meta.field_off = 0; fl.meta.type = ct; fl.meta.width = value_bytes(ct, ctx.structs);
                            fl.meta.is_f32 = (ct->prim == Prim::F32) ? 1 : 0;
                        } else {
                            ThinInstr& fl = emit(ThinOp::LoadFrame, fv, 0, 0, loc);
                            fl.meta.frame_off = loff; fl.meta.type = ct; fl.meta.width = value_bytes(ct, ctx.structs);
                            fl.meta.is_f32 = (ct->prim == Prim::F32) ? 1 : 0;
                        }
                        VReg ep2 = new_vreg(&type_i64());
                        ThinInstr& epl = emit(ThinOp::LoadFrame, ep2, 0, 0, loc);
                        epl.meta.frame_off = envptr_off; epl.meta.type = &type_i64(); epl.meta.width = 8;
                        ThinInstr& s = emit(ThinOp::StoreAddr, 0, fv, ep2, loc);
                        s.meta.frame_off = coff; s.meta.type = ct; s.meta.width = value_bytes(ct, ctx.structs);
                        s.meta.is_f32 = (ct->prim == Prim::F32) ? 1 : 0;
                    } else {
                        VReg vv = new_vreg(ct ? ct : &type_i64());
                        if (is_cell) {
                            VReg cp = new_vreg(&type_i64());
                            ThinInstr& cpl = emit(ThinOp::LoadFrame, cp, 0, 0, loc);
                            cpl.meta.frame_off = loff; cpl.meta.type = &type_i64(); cpl.meta.width = 8;
                            ThinInstr& vl = emit(ThinOp::LoadFrame, vv, cp, 0, loc);
                            vl.meta.field_off = 0; vl.meta.type = ct ? ct : &type_i64();
                            vl.meta.width = value_bytes(ct, ctx.structs);
                        } else {
                            ThinInstr& vl = emit(ThinOp::LoadFrame, vv, 0, 0, loc);
                            vl.meta.frame_off = loff; vl.meta.type = ct ? ct : &type_i64();
                            vl.meta.width = value_bytes(ct, ctx.structs);
                        }
                        VReg ep2 = new_vreg(&type_i64());
                        ThinInstr& epl = emit(ThinOp::LoadFrame, ep2, 0, 0, loc);
                        epl.meta.frame_off = envptr_off; epl.meta.type = &type_i64(); epl.meta.width = 8;
                        ThinInstr& s = emit(ThinOp::StoreAddr, 0, vv, ep2, loc);
                        s.meta.frame_off = coff; s.meta.type = ct ? ct : &type_i64(); s.meta.width = 8;
                        if (ct && ct->is_gc_ref) emit_gc_write_barrier(ep2, vv, loc);
                    }
                    continue;
                }
                auto lcit = compiling_lambda ? lambda_captures.find(cname)
                                             : lambda_captures.end();
                if (lcit != lambda_captures.end()) {
                    int32_t cap_env_off = lcit->second.offset;
                    bool outer_by_ref = lcit->second.by_ref;
                    bool store_ptr = inner_by_ref && outer_by_ref;
                    VReg oenv = new_vreg(&type_i64());
                    ThinInstr& oel = emit(ThinOp::LoadFrame, oenv, 0, 0, loc);
                    oel.meta.frame_off = lambda_env_off; oel.meta.type = &type_i64(); oel.meta.width = 8;
                    VReg nep = new_vreg(&type_i64());
                    ThinInstr& nepl = emit(ThinOp::LoadFrame, nep, 0, 0, loc);
                    nepl.meta.frame_off = envptr_off; nepl.meta.type = &type_i64(); nepl.meta.width = 8;
                    if (store_ptr) {
                        VReg ptr = new_vreg(&type_i64());
                        ThinInstr& pl = emit(ThinOp::LoadFrame, ptr, oenv, 0, loc);
                        pl.meta.field_off = cap_env_off; pl.meta.type = &type_i64(); pl.meta.width = 8;
                        ThinInstr& s = emit(ThinOp::StoreAddr, 0, ptr, nep, loc);
                        s.meta.frame_off = coff; s.meta.type = &type_i64(); s.meta.width = 8;
                        emit_gc_write_barrier(nep, ptr, loc);
                    } else if (outer_by_ref) {
                        // load ptr from [oenv + cap_env_off], then value at [ptr]
                        VReg ptr = new_vreg(&type_i64());
                        ThinInstr& pl = emit(ThinOp::LoadFrame, ptr, oenv, 0, loc);
                        pl.meta.field_off = cap_env_off; pl.meta.type = &type_i64(); pl.meta.width = 8;
                        if (ct && ct->is_float()) {
                            VReg fv = new_vreg(ct);
                            ThinInstr& fl = emit(ThinOp::LoadFrame, fv, ptr, 0, loc);
                            fl.meta.field_off = 0; fl.meta.type = ct; fl.meta.width = value_bytes(ct, ctx.structs);
                            fl.meta.is_f32 = (ct->prim == Prim::F32) ? 1 : 0;
                            ThinInstr& s = emit(ThinOp::StoreAddr, 0, fv, nep, loc);
                            s.meta.frame_off = coff; s.meta.type = ct; s.meta.width = value_bytes(ct, ctx.structs);
                            s.meta.is_f32 = (ct->prim == Prim::F32) ? 1 : 0;
                        } else {
                            VReg vv = new_vreg(ct ? ct : &type_i64());
                            ThinInstr& vl = emit(ThinOp::LoadFrame, vv, ptr, 0, loc);
                            vl.meta.field_off = 0; vl.meta.type = ct ? ct : &type_i64();
                            vl.meta.width = value_bytes(ct, ctx.structs);
                            ThinInstr& s = emit(ThinOp::StoreAddr, 0, vv, nep, loc);
                            s.meta.frame_off = coff; s.meta.type = ct ? ct : &type_i64(); s.meta.width = 8;
                        }
                    } else {
                        // outer by-value: load the value from [oenv + cap_env_off]
                        if (ct && ct->is_float()) {
                            VReg fv = new_vreg(ct);
                            ThinInstr& fl = emit(ThinOp::LoadFrame, fv, oenv, 0, loc);
                            fl.meta.field_off = cap_env_off; fl.meta.type = ct; fl.meta.width = value_bytes(ct, ctx.structs);
                            fl.meta.is_f32 = (ct->prim == Prim::F32) ? 1 : 0;
                            ThinInstr& s = emit(ThinOp::StoreAddr, 0, fv, nep, loc);
                            s.meta.frame_off = coff; s.meta.type = ct; s.meta.width = value_bytes(ct, ctx.structs);
                            s.meta.is_f32 = (ct->prim == Prim::F32) ? 1 : 0;
                        } else {
                            VReg vv = new_vreg(ct ? ct : &type_i64());
                            ThinInstr& vl = emit(ThinOp::LoadFrame, vv, oenv, 0, loc);
                            vl.meta.field_off = cap_env_off; vl.meta.type = ct ? ct : &type_i64();
                            vl.meta.width = value_bytes(ct, ctx.structs);
                            ThinInstr& s = emit(ThinOp::StoreAddr, 0, vv, nep, loc);
                            s.meta.frame_off = coff; s.meta.type = ct ? ct : &type_i64(); s.meta.width = 8;
                        }
                    }
                    continue;
                }
                // unresolvable capture: zero-fill the heap env slot
                VReg zero = new_vreg(&type_i64());
                ThinInstr& zi = emit(ThinOp::ConstInt, zero, 0, 0, loc);
                zi.imm.i = 0; zi.meta.type = &type_i64(); zi.meta.width = 8;
                VReg nep = new_vreg(&type_i64());
                ThinInstr& nepl = emit(ThinOp::LoadFrame, nep, 0, 0, loc);
                nepl.meta.frame_off = envptr_off; nepl.meta.type = &type_i64(); nepl.meta.width = 8;
                ThinInstr& s = emit(ThinOp::StoreAddr, 0, zero, nep, loc);
                s.meta.frame_off = coff; s.meta.type = &type_i64(); s.meta.width = 8;
            }
        } else if (le->env_size > 0) {
            // ---- stack-env backend (default) ----
            // alloc a frame temp sized to env_size (rounded up to 8)
            env_off = alloc_env_temp(le->env_size);
            for (size_t i = 0; i < le->captures.size(); ++i) {
                int32_t dst = env_off + le->capture_offsets[i];
                const std::string& cname = le->captures[i];
                const Type* ct = le->capture_types[i].get();
                const bool inner_by_ref = i < le->capture_by_ref.size() && le->capture_by_ref[i];
                auto cit = locals.find(cname);
                if (cit != locals.end()) {
                    int32_t loff = cit->second;
                    if (inner_by_ref) {
                        // store the ADDRESS of the frame slot into [frame+dst].
                        // FieldAddr(frame_off=0, field_off=loff) computes
                        // x29 + loff WITHOUT spilling back to loff (preserves
                        // the captured local's storage). Result in x9; the
                        // following StoreFrame consumes it.
                        VReg addr = new_vreg(&type_i64());
                        ThinInstr& a = emit(ThinOp::FieldAddr, addr, 0, 0, loc);
                        a.meta.frame_off = 0; a.meta.field_off = loff;
                        a.meta.type = &type_i64(); a.meta.width = 8;
                        ThinInstr& s = emit(ThinOp::StoreFrame, 0, addr, 0, loc);
                        s.meta.frame_off = dst; s.meta.type = &type_i64(); s.meta.width = 8;
                    } else if (ct && ct->is_float()) {
                        VReg fv = new_vreg(ct);
                        ThinInstr& fl = emit(ThinOp::LoadFrame, fv, 0, 0, loc);
                        fl.meta.frame_off = loff; fl.meta.type = ct; fl.meta.width = value_bytes(ct, ctx.structs);
                        fl.meta.is_f32 = (ct->prim == Prim::F32) ? 1 : 0;
                        ThinInstr& s = emit(ThinOp::StoreFrame, 0, fv, 0, loc);
                        s.meta.frame_off = dst; s.meta.type = ct; s.meta.width = value_bytes(ct, ctx.structs);
                        s.meta.is_f32 = (ct->prim == Prim::F32) ? 1 : 0;
                    } else {
                        VReg vv = new_vreg(ct ? ct : &type_i64());
                        ThinInstr& vl = emit(ThinOp::LoadFrame, vv, 0, 0, loc);
                        vl.meta.frame_off = loff; vl.meta.type = ct ? ct : &type_i64();
                        vl.meta.width = value_bytes(ct, ctx.structs);
                        ThinInstr& s = emit(ThinOp::StoreFrame, 0, vv, 0, loc);
                        s.meta.frame_off = dst; s.meta.type = ct ? ct : &type_i64(); s.meta.width = 8;
                    }
                    continue;
                }
                // #20 nested-lambda transitive capture (stack env)
                auto lcit = compiling_lambda ? lambda_captures.find(cname)
                                             : lambda_captures.end();
                if (lcit != lambda_captures.end()) {
                    int32_t cap_env_off = lcit->second.offset;
                    bool outer_by_ref = lcit->second.by_ref;
                    bool store_ptr = inner_by_ref && outer_by_ref && !(ct && ct->is_float());
                    VReg oenv = new_vreg(&type_i64());
                    ThinInstr& oel = emit(ThinOp::LoadFrame, oenv, 0, 0, loc);
                    oel.meta.frame_off = lambda_env_off; oel.meta.type = &type_i64(); oel.meta.width = 8;
                    if (store_ptr) {
                        VReg ptr = new_vreg(&type_i64());
                        ThinInstr& pl = emit(ThinOp::LoadFrame, ptr, oenv, 0, loc);
                        pl.meta.field_off = cap_env_off; pl.meta.type = &type_i64(); pl.meta.width = 8;
                        ThinInstr& s = emit(ThinOp::StoreFrame, 0, ptr, 0, loc);
                        s.meta.frame_off = dst; s.meta.type = &type_i64(); s.meta.width = 8;
                    } else if (outer_by_ref) {
                        VReg ptr = new_vreg(&type_i64());
                        ThinInstr& pl = emit(ThinOp::LoadFrame, ptr, oenv, 0, loc);
                        pl.meta.field_off = cap_env_off; pl.meta.type = &type_i64(); pl.meta.width = 8;
                        if (ct && ct->is_float()) {
                            VReg fv = new_vreg(ct);
                            ThinInstr& fl = emit(ThinOp::LoadFrame, fv, ptr, 0, loc);
                            fl.meta.field_off = 0; fl.meta.type = ct; fl.meta.width = value_bytes(ct, ctx.structs);
                            fl.meta.is_f32 = (ct->prim == Prim::F32) ? 1 : 0;
                            ThinInstr& s = emit(ThinOp::StoreFrame, 0, fv, 0, loc);
                            s.meta.frame_off = dst; s.meta.type = ct; s.meta.width = value_bytes(ct, ctx.structs);
                            s.meta.is_f32 = (ct->prim == Prim::F32) ? 1 : 0;
                        } else {
                            VReg vv = new_vreg(ct ? ct : &type_i64());
                            ThinInstr& vl = emit(ThinOp::LoadFrame, vv, ptr, 0, loc);
                            vl.meta.field_off = 0; vl.meta.type = ct ? ct : &type_i64();
                            vl.meta.width = value_bytes(ct, ctx.structs);
                            ThinInstr& s = emit(ThinOp::StoreFrame, 0, vv, 0, loc);
                            s.meta.frame_off = dst; s.meta.type = ct ? ct : &type_i64(); s.meta.width = 8;
                        }
                    } else {
                        if (ct && ct->is_float()) {
                            VReg fv = new_vreg(ct);
                            ThinInstr& fl = emit(ThinOp::LoadFrame, fv, oenv, 0, loc);
                            fl.meta.field_off = cap_env_off; fl.meta.type = ct; fl.meta.width = value_bytes(ct, ctx.structs);
                            fl.meta.is_f32 = (ct->prim == Prim::F32) ? 1 : 0;
                            ThinInstr& s = emit(ThinOp::StoreFrame, 0, fv, 0, loc);
                            s.meta.frame_off = dst; s.meta.type = ct; s.meta.width = value_bytes(ct, ctx.structs);
                            s.meta.is_f32 = (ct->prim == Prim::F32) ? 1 : 0;
                        } else {
                            VReg vv = new_vreg(ct ? ct : &type_i64());
                            ThinInstr& vl = emit(ThinOp::LoadFrame, vv, oenv, 0, loc);
                            vl.meta.field_off = cap_env_off; vl.meta.type = ct ? ct : &type_i64();
                            vl.meta.width = value_bytes(ct, ctx.structs);
                            ThinInstr& s = emit(ThinOp::StoreFrame, 0, vv, 0, loc);
                            s.meta.frame_off = dst; s.meta.type = ct ? ct : &type_i64(); s.meta.width = 8;
                        }
                    }
                    continue;
                }
                // unresolvable capture: zero-fill the env slot
                VReg zero = new_vreg(&type_i64());
                ThinInstr& zi = emit(ThinOp::ConstInt, zero, 0, 0, loc);
                zi.imm.i = 0; zi.meta.type = &type_i64(); zi.meta.width = 8;
                ThinInstr& s = emit(ThinOp::StoreFrame, 0, zero, 0, loc);
                s.meta.frame_off = dst; s.meta.type = &type_i64(); s.meta.width = 8;
            }
        }
        // Build the {slot, env_ptr} value as 2 consecutive vregs (slice ABI).
        // Store both words into a 16-byte temp slot, then load the slice from
        // it (load_scalar_local produces 2 frame-backed vregs). This avoids
        // the FieldAddr op's result-spill-to-frame_off semantics (which would
        // corrupt the env region) + ensures both words are durably frame-backed
        // for any consumer (StoreFrame to a local, a lambda call, etc.).
        int32_t lam_slot = alloc_temp(lty);
        // slot word. The slot is an i64 fn-handle value (the dispatch slot),
        // NOT a 2-word lambda value — the env_ptr word is stored separately
        // below. Store it as a SCALAR i64 (type=&type_i64()), NOT lty (the
        // lambda type): a StoreFrame with meta.type = lty triggers the emit's
        // slice/lambda 2-word store path, which loads src1 AND src1+1 (the
        // not-yet-materialized env_ptr word) and writes garbage into the
        // env_ptr half of the lambda value. That left the callee receiving
        // env_ptr = the captured VALUE (e.g. 40) instead of the env region
        // address, so the body's [env_ptr+offset] load dereferenced 40
        // (EXC_BAD_ACCESS at 0x28). The 16-byte lam_slot is still allocated
        // with lty (so the trailing load_scalar_local loads both words as a
        // slice); only THIS word's store is scalar.
        {
            VReg sv = new_vreg(&type_i64());
            ThinInstr& si = emit(ThinOp::ConstInt, sv, 0, 0, loc);
            si.imm.i = int64_t(le->slot); si.meta.type = &type_i64(); si.meta.width = 8;
            ThinInstr& ss = emit(ThinOp::StoreFrame, 0, sv, 0, loc);
            ss.meta.frame_off = lam_slot; ss.meta.type = &type_i64(); ss.meta.width = 8;
        }
        // env_ptr word
        if (gc_env) {
            // env_ptr = load the heap ptr from its frame slot, store to lam_slot+8
            VReg ep = new_vreg(&type_i64());
            ThinInstr& el = emit(ThinOp::LoadFrame, ep, 0, 0, loc);
            el.meta.frame_off = envptr_off; el.meta.type = &type_i64(); el.meta.width = 8;
            ThinInstr& es = emit(ThinOp::StoreFrame, 0, ep, 0, loc);
            es.meta.frame_off = lam_slot + 8; es.meta.type = &type_i64(); es.meta.width = 8;
        } else if (le->env_size > 0) {
            // env_ptr = address of the stack env region [frame + env_off].
            // FieldAddr with frame_off=0 + field_off=env_off computes
            // x29 + env_off WITHOUT spilling the result back to env_off (the
            // emit's spill-back is gated on frame_off != 0). The result stays
            // in x9; the immediately-following StoreFrame consumes it.
            VReg addr = new_vreg(&type_i64());
            ThinInstr& a = emit(ThinOp::FieldAddr, addr, 0, 0, loc);
            a.meta.frame_off = 0; a.meta.field_off = env_off;
            a.meta.type = &type_i64(); a.meta.width = 8;
            ThinInstr& as = emit(ThinOp::StoreFrame, 0, addr, 0, loc);
            as.meta.frame_off = lam_slot + 8; as.meta.type = &type_i64(); as.meta.width = 8;
        } else {
            VReg z = new_vreg(&type_i64());
            ThinInstr& zi = emit(ThinOp::ConstInt, z, 0, 0, loc);
            zi.imm.i = 0; zi.meta.type = &type_i64(); zi.meta.width = 8;
            ThinInstr& zs = emit(ThinOp::StoreFrame, 0, z, 0, loc);
            zs.meta.frame_off = lam_slot + 8; zs.meta.type = &type_i64(); zs.meta.width = 8;
        }
        if (non_serializable_reason.empty())
            non_serializable_reason = gc_env
                ? "lambda env is a GC heap allocation (process-local pin)"
                : "lambda env is a stack-frame-local allocation";
        // load the {slot, env_ptr} slice from the temp slot (2 frame-backed vregs)
        return load_scalar_local(lam_slot, lty, loc);
    }
    if (auto* h = ast_as<const FnHandleExpr*>(&ex)) {
        if (h->is_cross_module) {
            // v1.0 Tier 2 cross-module handles (plan_MACOS_ARM64.md Phase 8):
            // sema stamped cross_module_id + cross_module_slot from the linked-
            // module export table. Bake the packed handle as a ConstInt, exactly
            // as the tree-walker does (codegen.cpp FnHandleExpr eval):
            //   handle = (1<<63) | (module_id << 32) | slot
            // Bit 63 is the cross-module flag (an intra-module handle is a bare
            // slot, never bit 63 set, so the spaces never collide). The handle
            // is an i64 (is_fn_handle type). The CALL through it lowers to a
            // CallIndirect with this vreg as src1; emit_arm64's CallTargetGuard
            // tests bit 63 to skip the intra-module allowlist, and
            // emit_indirect_call tests bit 63 again to dispatch via the module
            // registry (ModuleRegistryBase -> [mod_id*8] -> [slot*8] -> blr) +
            // validate via the handle-records table. The process-local
            // records/registry bases make this non-serializable to .em (the
            // same constraint as the intra-module allowlist).
            uint64_t handle = (uint64_t(1) << 63)
                            | (uint64_t(h->cross_module_id) << 32)
                            | uint64_t(uint32_t(h->cross_module_slot));
            VReg v = new_vreg(ex.ty ? ex.ty : &type_i64());
            ThinInstr& in = emit(ThinOp::ConstInt, v, 0, 0, loc);
            in.imm.i = int64_t(handle);
            in.meta.type = ex.ty ? ex.ty : &type_i64();
            in.meta.width = 8;
            if (non_serializable_reason.empty())
                non_serializable_reason =
                    "cross-module function handle requires process-local module-records storage";
            return { LoweredValue::Scalar, v, 0, ex.ty ? ex.ty : &type_i64() };
        }
        VReg v = new_vreg(ex.ty ? ex.ty : &type_i64());
        ThinInstr& in = emit(ThinOp::ConstInt, v, 0, 0, loc);
        in.imm.i = int64_t(h->slot); in.meta.type = ex.ty ? ex.ty : &type_i64();
        in.meta.width = 8;
        return { LoweredValue::Scalar, v, 0, ex.ty ? ex.ty : &type_i64() };
    }
    if (auto* u = ast_as<const UnaryExpr*>(&ex)) {
        LoweredValue operand = lower_expr(*u->operand);
        const Type* ot = u->operand->ty;
        if (u->op == UnaryExpr::Op::Not) {
            VReg res = new_vreg(&type_bool());
            ThinInstr& in = emit(ThinOp::Not, res, operand.vreg, 0, loc);
            in.meta.type = &type_bool(); in.meta.width = 1;
            return { LoweredValue::Scalar, res, 0, &type_bool() };
        }
        if (u->op == UnaryExpr::Op::Neg) {
            if (ot && ot->is_float()) {
                // operand * -1.0: exact for every finite value and infinity, and it keeps the sign of zero
                // (-(+0.0) is -0.0, as on the tree-walker; `0.0 - x` gave +0.0, so 1.0 / -(0.0) was +inf
                // here and -inf there). A NaN stays a NaN.
                bool f64 = ot->prim == Prim::F64;
                VReg m1 = new_vreg(ot);
                ThinInstr& z = emit(ThinOp::ConstFloat, m1, 0, 0, loc);
                z.imm.f = -1.0; z.meta.type = ot; z.meta.is_f32 = f64 ? 0 : 1; z.meta.width = f64 ? 8 : 4;
                VReg res = new_vreg(ot);
                ThinInstr& in = emit(ThinOp::FMul, res, operand.vreg, m1, loc);
                in.meta.type = ot; in.meta.is_f32 = f64 ? 0 : 1; in.meta.width = f64 ? 8 : 4;
                return { LoweredValue::Scalar, res, 0, ot };
            }
            // A minus applied DIRECTLY to an integer literal is exempt: the lexer
            // wraps 9223372036854775808 to INT64_MIN and Neg wraps it back.
            if (!ast_as<const IntLit*>(u->operand.get()))
                emit_int_overflow_check(checked::Op::Neg, operand.vreg, 0, 0, ot, loc);
            VReg res = new_vreg(ot);
            ThinInstr& in = emit(ThinOp::Neg, res, operand.vreg, 0, loc);
            in.meta.type = ot; in.meta.width = value_bytes(ot, ctx.structs);
            return { LoweredValue::Scalar, res, 0, ot };
        }
        // BitNot
        VReg res = new_vreg(ot);
        ThinInstr& in = emit(ThinOp::BitNot, res, operand.vreg, 0, loc);
        in.meta.type = ot; in.meta.width = value_bytes(ot, ctx.structs);
        return { LoweredValue::Scalar, res, 0, ot };
    }
    if (auto* c = ast_as<const CastExpr*>(&ex)) {
        const Type* from = c->operand->ty;
        const Type* to = c->to.get();
        const bool plain_from_int = from && from->is_int() && !from->is_fn_handle && from->struct_name.empty();
        const bool plain_to_int = to && to->is_int() && !to->is_fn_handle && to->struct_name.empty();
        const bool by_value_aggregate = from && (from->array_len > 0 ||
            is_struct_value_type(from, ctx.structs));
        LoweredValue operand = lower_expr(*c->operand);
        if (c->enum_check && plain_from_int && to && !to->enum_name.empty() && operand.kind == LoweredValue::Scalar && operand.vreg) {
            // `n as E`: compare the number with the ranges of E's values (compare and branch, like a match) and trap
            // when none holds. The ranges are cut to what `from` can hold first.
            const int bits = int(value_bytes(from, ctx.structs)) * 8;
            const bool uns = from->is_uint();
            auto cmp = [&](VReg a, int64_t k, uint8_t op) {
                VReg kv = new_vreg(from);
                ThinInstr& ci = emit(ThinOp::ConstInt, kv, 0, 0, loc);
                ci.imm.i = k; ci.meta.type = from; ci.meta.width = value_bytes(from, ctx.structs);
                VReg r = new_vreg(&type_bool());
                ThinInstr& cb = emit(ThinOp::Cmp, r, a, kv, loc);
                cb.meta.cmp = op; cb.meta.type = from; cb.meta.width = value_bytes(from, ctx.structs);
                cb.meta.is_unsigned = uns ? 1 : 0;
                return r;
            };
            const std::vector<std::pair<int64_t, int64_t>> rs =
                enum_cast_test_ranges(c->enum_ranges, bits, uns, to->prim == Prim::U64);
            const uint32_t ok_bb = new_block(), bad_bb = new_block();
            for (size_t i = 0; i < rs.size(); ++i) {
                const uint32_t next = (i + 1 < rs.size()) ? new_block() : bad_bb;
                if (rs[i].first == rs[i].second) {
                    set_term_branch(cmp(operand.vreg, rs[i].first, 0), ok_bb, next);
                } else {
                    const uint32_t mid = new_block();
                    set_term_branch(cmp(operand.vreg, rs[i].first, 5), mid, next);   // number >= lo
                    enter_block(mid);
                    set_term_branch(cmp(operand.vreg, rs[i].second, 3), ok_bb, next);   // number <= hi
                }
                enter_block(next);
            }
            if (rs.empty()) set_term_jmp(bad_bb);
            enter_block(bad_bb);
            set_term_trap(uint8_t(TrapReason::BoundsCheck), c->loc, intern_trap_text(c->enum_trap));
            enter_block(ok_bb);
            if (from->prim == to->prim) return { LoweredValue::Scalar, operand.vreg, 0, to };
            VReg res = new_vreg(to);
            ThinInstr& in = emit(ThinOp::Cast, res, operand.vreg, 0, loc);
            in.meta.type = to; in.meta.width = value_bytes(to, ctx.structs);
            return { LoweredValue::Scalar, res, 0, to };
        }
        if (from && to && from->same(*to)) {
            // same-type no-op. A by-value aggregate stays an Aggregate frame
            // value (its consumer copies the full size, K3).
            if (by_value_aggregate && operand.kind != LoweredValue::Aggregate) {
                fail("same-type aggregate cast of an operand with no aggregate lowering");
                return { LoweredValue::Scalar, 0, 0, to };
            }
            return operand;
        }
        if (by_value_aggregate) {
            fail("cast of a by-value aggregate to a different type");
            return { LoweredValue::Scalar, 0, 0, to };
        }
        if (plain_from_int && plain_to_int) {
            VReg res = new_vreg(to);
            ThinInstr& in = emit(ThinOp::Cast, res, operand.vreg, 0, loc);
            in.meta.type = to; in.meta.width = value_bytes(to, ctx.structs);
            return { LoweredValue::Scalar, res, 0, to };
        }
        if (from && to && from->is_float() && to->is_float()) {
            VReg res = new_vreg(to);
            ThinInstr& in = emit(ThinOp::Cast, res, operand.vreg, 0, loc);
            in.meta.type = to; in.meta.is_f32 = (to->prim == Prim::F32) ? 1 : 0; in.meta.width = (to->prim == Prim::F32) ? 4 : 8;
            return { LoweredValue::Scalar, res, 0, to };
        }
        if (plain_from_int && to && to->is_float()) {
            VReg res = new_vreg(to);
            ThinInstr& in = emit(ThinOp::Cast, res, operand.vreg, 0, loc);
            in.meta.type = to; in.meta.is_f32 = (to->prim == Prim::F32) ? 1 : 0; in.meta.width = (to->prim == Prim::F32) ? 4 : 8;
            return { LoweredValue::Scalar, res, 0, to };
        }
        if (from && from->is_float() && plain_to_int) {   // signed or unsigned target (D4: saturating)
            VReg res = new_vreg(to);
            ThinInstr& in = emit(ThinOp::Cast, res, operand.vreg, 0, loc);
            in.meta.type = to; in.meta.width = value_bytes(to, ctx.structs);
            return { LoweredValue::Scalar, res, 0, to };
        }
        // unreachable for sema-clean programs: fail closed (a mid-block Trap
        // term would still let the instrs appended after it run first).
        fail("unsupported cast");
        return { LoweredValue::Scalar, 0, 0, to };
    }
    if (auto* t = ast_as<const TernaryExpr*>(&ex)) {
        const Type* rt = ex.ty ? ex.ty : t->then_e->ty;
        // Write aggregate arms directly into the join temp (avoids copying
        // globals/calls/literals/places/nested ternaries through an extra temp).
        if (is_by_value_aggregate(rt)) {
            int32_t res_tmp = acquire_value_temp(rt);  // RC30: pooled
            store_value_to_frame(*t, rt, res_tmp, loc);
            return { LoweredValue::Aggregate, 0, res_tmp, rt };
        }
        LoweredValue cond = lower_expr(*t->cond);
        VReg zero = new_vreg(t->cond->ty);
        ThinInstr& z = emit(ThinOp::ConstInt, zero, 0, 0, loc); z.imm.i = 0; z.meta.type = t->cond->ty; z.meta.width = value_bytes(t->cond->ty, ctx.structs);
        VReg cbool = new_vreg(&type_bool());
        ThinInstr& cb = emit(ThinOp::Cmp, cbool, cond.vreg, zero, loc);
        cb.meta.cmp = 0; cb.meta.type = t->cond->ty; cb.meta.width = value_bytes(t->cond->ty, ctx.structs);
        cb.meta.is_unsigned = (t->cond->ty && t->cond->ty->is_uint()) ? 1 : 0;
        uint32_t then_bb = new_block(), else_bb = new_block(), end_bb = new_block();
        set_term_branch(cbool, else_bb, then_bb);  // cond==0 -> else, else then
        // A slice/lambda pair result is joined through ONE frame temp written
        // by both arms (a 2-word Move pair is not frame-backed at the join).
        const bool res_pair = is_pair_type(rt);
        const bool res_float = rt && rt->is_float();
        // R7: `c ? f() : g();` with void arms (an expression statement) has no
        // value: lower each arm for its side effects only.
        const bool res_void = !rt || rt->is_void();
        int32_t res_tmp = 0;
        VReg res = 0;
        if (res_pair) res_tmp = alloc_temp(rt);
        else if (!res_void) res = new_vreg(rt);
        auto arm = [&](const Expr& arm_e) {
            LoweredValue v = lower_expr(arm_e);
            if (res_void) return;
            if (res_pair) {
                if (v.kind != LoweredValue::Slice || v.vreg == 0) { fail("ternary slice arm has no slice lowering"); return; }
                LoweredValue sv = v; sv.ty = rt;
                store_scalar_local(sv, res_tmp, loc);
            } else {
                if (v.vreg == 0) { fail("ternary arm has no lowering"); return; }
                ThinInstr& m = emit(ThinOp::Move, res, v.vreg, 0, loc);
                m.meta.type = rt; m.meta.width = value_bytes(rt, ctx.structs);
                if (res_float) m.meta.is_f32 = (rt->prim == Prim::F32) ? 1 : 0;
            }
        };
        // then_bb
        enter_block(then_bb);
        arm(*t->then_e);
        if (cur_block().term.kind == TermKind::None) set_term_jmp(end_bb);
        // else_bb
        enter_block(else_bb);
        arm(*t->else_e);
        if (cur_block().term.kind == TermKind::None) set_term_jmp(end_bb);
        // end_bb: continue
        enter_block(end_bb);
        if (res_void) return { LoweredValue::Scalar, 0, 0, rt };
        if (res_pair) return load_scalar_local(res_tmp, rt, loc);
        return { LoweredValue::Scalar, res, 0, rt };
    }
    if (auto* a = ast_as<const AssignExpr*>(&ex)) {
        // handled by a dedicated helper to keep this dispatch readable
        // (compound / postfix / struct-call-target / index/field targets)
        // fall through to the dedicated lowering below
        // ---- simple (non-compound) assignment ----
        if (!a->compound) {
            // aggregate-local/global REASSIGNMENT (`x = mk()` where mk returns a struct or fixed array)
            if (auto* call = ast_as<const CallExpr*>(a->value.get())) {
                const Type* ct = call->ty;
                if (is_by_value_aggregate(ct)) {
                    if (auto* id = ast_as<Ident*>(a->target.get())) {
                        auto it = locals.find(id->name);
                        if (it != locals.end()) {
                            LoweredValue v = lower_call(*call, it->second, 0, loc);
                            return v;  // the call wrote through the hidden ptr; value is the aggregate
                        }
                        int32_t goff = 0; const Type* gty = nullptr;
                        if (resolve_global(id->name, goff, gty)) {
                            // materialize into a temp, then copy temp -> global
                            // (RC30: pooled; a discarding statement releases it)
                            int32_t temp_off = acquire_value_temp(ct);
                            lower_call(*call, temp_off, 0, loc);
                            copy_frame_global(goff, temp_off, agg_size(ct), loc);
                            // R1: the expression's value is the FRAME temp that
                            // holds it. `goff` is a globals-block offset; as an
                            // Aggregate frame_off it addressed [x29 + goff]
                            // (saved FP/LR and the caller's frame).
                            return { LoweredValue::Aggregate, 0, temp_off, ct };
                        }
                    }
                }
            }
            LoweredValue val = lower_expr(*a->value);
            store_to_target(*a->target, val, loc);
            return val;
        }
        // ---- compound assignment ----
        const Type* tt = a->target->ty;
        if (is_by_value_aggregate(tt) || is_pair_type(tt)) {
            fail("compound assignment to an aggregate/slice target");
            return { LoweredValue::Scalar, 0, 0, tt };
        }
        // F79: an element/field target is resolved ONCE (index evaluated and
        // bounds-checked once, address kept in a frame-backed vreg across the
        // value's evaluation) and read + written through that one place —
        // `a[f()] += 1` / `a[f()]++` call f() exactly once (TYPE_SYSTEM §11.2,
        // §11.3). A plain identifier has no side effects: keep its path.
        const bool place_target = ast_as<const IndexExpr*>(a->target.get()) ||
                                  ast_as<const FieldExpr*>(a->target.get()) ||
                                  ast_as<const DerefExpr*>(a->target.get());
        Place tplace;
        LoweredValue cur;
        if (place_target) {
            if (!resolve_place(*a->target, tplace, /*durable=*/true, /*for_store=*/true)) {
                fail("unsupported compound-assignment target shape (not addressable storage)");
                return { LoweredValue::Scalar, 0, 0, tt };
            }
            cur = read_place(tplace, loc);  // read current
        } else {
            cur = lower_expr(*a->target);  // read current
        }
        LoweredValue val = lower_expr(*a->value);
        LoweredValue result;
        if (tt && tt->is_float()) {
            bool f64 = tt->prim == Prim::F64;
            ThinOp op = ThinOp::FAdd;
            switch (*a->compound) {
            case BinExpr::Op::Add: op = ThinOp::FAdd; break;
            case BinExpr::Op::Sub: op = ThinOp::FSub; break;
            case BinExpr::Op::Mul: op = ThinOp::FMul; break;
            case BinExpr::Op::Div: op = ThinOp::FDiv; break;
            default: break;
            }
            VReg r = new_vreg(tt);
            ThinInstr& in = emit(op, r, cur.vreg, val.vreg, loc);
            in.meta.type = tt; in.meta.is_f32 = f64 ? 0 : 1; in.meta.width = f64 ? 8 : 4;
            result = { LoweredValue::Scalar, r, 0, tt };
        } else {
            bool is_div = (*a->compound == BinExpr::Op::Div || *a->compound == BinExpr::Op::Mod);
            bool is_unsigned = tt && tt->is_uint();
            if (is_div && !is_unsigned) emit_div_overflow_check(cur.vreg, val.vreg, 0, tt, loc);
            ThinOp op = ThinOp::Add;
            switch (*a->compound) {
            case BinExpr::Op::Add: op = ThinOp::Add; break;
            case BinExpr::Op::Sub: op = ThinOp::Sub; break;
            case BinExpr::Op::Mul: op = ThinOp::Mul; break;
            case BinExpr::Op::Div: op = ThinOp::Div; break;
            case BinExpr::Op::Mod: op = ThinOp::Mod; break;
            case BinExpr::Op::And: op = ThinOp::And; break;
            case BinExpr::Op::Or:  op = ThinOp::Or;  break;
            case BinExpr::Op::Xor: op = ThinOp::Xor; break;
            case BinExpr::Op::Shl: op = ThinOp::Shl; break;
            case BinExpr::Op::Shr: op = ThinOp::Shr; break;
            default: break;
            }
            // D2: guard the primary + - * (compound and ++/--) between the read of the
            // current value and the op. The postfix `old` recompute below is internal.
            if (op == ThinOp::Add || op == ThinOp::Sub || op == ThinOp::Mul)
                emit_int_overflow_check(op == ThinOp::Add ? checked::Op::Add
                                        : op == ThinOp::Sub ? checked::Op::Sub : checked::Op::Mul,
                                        cur.vreg, val.vreg, 0, tt, loc);
            VReg r = new_vreg(tt);
            ThinInstr& in = emit(op, r, cur.vreg, val.vreg, loc);
            in.meta.type = tt; in.meta.width = value_bytes(tt, ctx.structs);
            in.meta.is_unsigned = is_unsigned ? 1 : 0;
            result = { LoweredValue::Scalar, r, 0, tt };
        }
        if (place_target) store_place(tplace, result, loc);
        else              store_to_target(*a->target, result, loc);
        if (a->postfix) {
            // result of the expression is the OLD value: cur -/+ 1 (mirrors tree-walker)
            if (tt && tt->is_float()) {
                bool f64 = tt->prim == Prim::F64;
                VReg one = new_vreg(tt);
                ThinInstr& z = emit(ThinOp::ConstFloat, one, 0, 0, loc);
                z.imm.f = 1.0; z.meta.type = tt; z.meta.is_f32 = f64 ? 0 : 1; z.meta.width = f64 ? 8 : 4;
                VReg old = new_vreg(tt);
                ThinOp rev = (*a->compound == BinExpr::Op::Add) ? ThinOp::FSub : ThinOp::FAdd;
                ThinInstr& in = emit(rev, old, result.vreg, one, loc);
                in.meta.type = tt; in.meta.is_f32 = f64 ? 0 : 1; in.meta.width = f64 ? 8 : 4;
                return { LoweredValue::Scalar, old, 0, tt };
            }
            VReg old = new_vreg(tt);
            ThinInstr& in = emit((*a->compound == BinExpr::Op::Add) ? ThinOp::Sub : ThinOp::Add,
                                 old, result.vreg, 0, loc);
            in.imm.i = 1;  // immediate 1 (src2 as imm when used with imm)
            in.meta.type = tt; in.meta.width = value_bytes(tt, ctx.structs);
            return { LoweredValue::Scalar, old, 0, tt };
        }
        return result;
    }
    if (auto* c = ast_as<const CallExpr*>(&ex)) {
        if (c->elided) return { LoweredValue::Scalar, 0, 0, ex.ty };  // compile-time-folded assert_eq_*: no instrs
        return lower_call(*c, 0, 0, loc);
    }
    if (auto* lf = ast_as<const FieldExpr*>(&ex); lf && lf->is_len) {
        // GA-LANG-04: `.len` / len(x). A slice's length is the second word of
        // its {ptr,len} pair; a fixed array / string literal is sema's constant.
        // The base is still evaluated (place resolution runs its bounds and
        // null checks) unless it is a plain local / global path.
        const Expr& lb = *lf->base;
        const bool slice_base = lf->len_const < 0;
        const bool pure_path = [&] {
            const Expr* x = &lb;
            while (auto* f2 = ast_as<const FieldExpr*>(x)) {
                if (f2->base && f2->base->ty && f2->base->ty->is_gc_ref) return false;
                x = f2->base.get();
            }
            return ast_as<const Ident*>(x) != nullptr || ast_as<const StringLit*>(x) != nullptr;
        }();
        LoweredValue sv{};
        if (slice_base || !pure_path) {
            Place bp;
            if (resolve_place(lb, bp, /*durable=*/false)) sv = read_place(bp, loc);
            else sv = lower_expr(lb);
        }
        if (!slice_base) {
            VReg cv = new_vreg(&type_i64());
            ThinInstr& ci = emit(ThinOp::ConstInt, cv, 0, 0, loc);
            ci.imm.i = lf->len_const; ci.meta.type = &type_i64(); ci.meta.width = 8;
            return { LoweredValue::Scalar, cv, 0, &type_i64() };
        }
        sv = home_slice(sv, loc);
        if (sv.kind != LoweredValue::Slice || sv.vreg == 0) {
            fail("`.len` of something that did not lower to a slice");
            return { LoweredValue::Scalar, 0, 0, &type_i64() };
        }
        VReg res = new_vreg(&type_i64());
        ThinInstr& m = emit(ThinOp::Move, res, sv.vreg + 1, 0, loc);
        m.meta.type = &type_i64(); m.meta.width = 8;
        return { LoweredValue::Scalar, res, 0, &type_i64() };
    }
    if (ast_as<const IndexExpr*>(&ex) || ast_as<const FieldExpr*>(&ex)) {
        // Element / field reads go through the shared place resolver: one
        // base resolution (local / global / slice / element / field chains),
        // the index evaluated ONCE with its bounds check, then a read of the
        // addressed value. Shapes it cannot address fail closed (F13 / F98 /
        // F122) instead of returning VReg 0 (a stale register).
        Place p;
        if (!resolve_place(ex, p, /*durable=*/false)) {
            fail("unsupported element/field access shape");
            return { LoweredValue::Scalar, 0, 0, ex.ty };
        }
        return read_place(p, loc);
    }
    if (auto* v = ast_as<const ViewExpr*>(&ex)) {
        // arr[..]: fixed array T[N] -> slice {ptr=&arr, len=N}
        // GA-LANG-04: s[..] on a slice is the slice itself; s[lo..hi] / s[lo..]
        // / s[..hi] build {ptr + lo*esz, hi - lo} after BoundsCheck(hi, len+1)
        // and BoundsCheck(lo, hi+1). Evaluation order: base, lo, hi.
        const Type* st = ex.ty;
        const bool sub = v->lo || v->hi;
        const bool base_slice = v->base->ty && v->base->ty->is_slice;
        if (base_slice && !sub) return home_slice(lower_expr(*v->base), loc);
        // base first, as a HOMED {ptr,len} pair (lo/hi may contain calls)
        LoweredValue sv{};
        int64_t n = 0;
        if (base_slice) {
            sv = home_slice(lower_expr(*v->base), loc);
            if (sv.kind != LoweredValue::Slice || sv.vreg == 0) {
                fail("sub-slice of an unlowerable slice");
                return { LoweredValue::Slice, 0, 0, st };
            }
        }
        Place bp;
        const bool durable = sub;   // plain a[..] keeps its non-durable path unchanged
        if (!base_slice) {
            if (!resolve_place(*v->base, bp, durable) || !bp.ty || bp.ty->array_len == 0) {
                fail("view `[..]` of something that is not an addressable fixed array");
                return { LoweredValue::Slice, 0, 0, st };
            }
            n = int64_t(bp.ty->array_len);
        }
        if (!base_slice && (bp.kind == Place::Frame || bp.kind == Place::Global)) {
            VReg ptr = new_slice_vregs(st); VReg len = ptr + 1;
            ThinInstr& mk = emit(ThinOp::MakeSlice, ptr, 0, 0, loc);
            if (bp.kind == Place::Global) { mk.meta.base_kind = AbsFixup::GlobalsBase; mk.meta.addend = uint32_t(bp.off); }
            else mk.meta.frame_off = bp.off;
            mk.meta.len = int32_t(n); mk.meta.type = st; mk.meta.width = 8;
            ThinInstr& l = emit(ThinOp::ConstInt, len, 0, 0, loc);
            l.imm.i = n; l.meta.type = &type_i64(); l.meta.width = 8;
            // K4: MakeSlice leaves {ptr,len} in the result registers only.
            sv = home_slice({ LoweredValue::Slice, ptr, 0, st }, loc);
            if (!sub) return sv;
        } else if (!base_slice) {
            // element / pointer-based array: build {addr+disp, N} in a 16-byte temp
            int32_t tmp = alloc_temp(st);
            VReg pv = bp.addr;
            if (bp.off != 0) {
                pv = new_vreg(&type_i64());
                ThinInstr& ad = emit(ThinOp::Add, pv, bp.addr, 0, loc);
                ad.imm.i = bp.off; ad.meta.type = &type_i64(); ad.meta.width = 8;
            }
            ThinInstr& sp = emit(ThinOp::StoreFrame, 0, pv, 0, loc);
            sp.meta.frame_off = tmp; sp.meta.type = &type_i64(); sp.meta.width = 8;
            VReg lv = new_vreg(&type_i64());
            ThinInstr& lc = emit(ThinOp::ConstInt, lv, 0, 0, loc);
            lc.imm.i = n; lc.meta.type = &type_i64(); lc.meta.width = 8;
            ThinInstr& sl = emit(ThinOp::StoreFrame, 0, lv, 0, loc);
            sl.meta.frame_off = tmp + 8; sl.meta.type = &type_i64(); sl.meta.width = 8;
            sv = load_scalar_local(tmp, st, loc);
            if (!sub) return sv;
        }
        // ---- sub-slice ----
        auto const_i64 = [&](int64_t c) {
            VReg r = new_vreg(&type_i64());
            ThinInstr& ci = emit(ThinOp::ConstInt, r, 0, 0, loc);
            ci.imm.i = c; ci.meta.type = &type_i64(); ci.meta.width = 8;
            return r;
        };
        const VReg base_ptr = sv.vreg, base_len = sv.vreg + 1;
        const bool proven = v->bounds_proven && !base_slice;
        VReg lo = 0, hi = 0;
        if (proven) {
            lo = const_i64(v->lo_const);
            hi = const_i64(v->hi_const);
        } else {
            // lo then hi; lo's vreg stays live across hi (a call in hi: same as BinExpr's lhs)
            if (v->lo) {
                LoweredValue lv = lower_expr(*v->lo);
                if (lv.kind != LoweredValue::Scalar || lv.vreg == 0) { fail("sub-slice bound did not lower"); return { LoweredValue::Slice, 0, 0, st }; }
                lo = lv.vreg;
            } else lo = const_i64(0);
            if (v->hi) {
                LoweredValue hv = lower_expr(*v->hi);
                if (hv.kind != LoweredValue::Scalar || hv.vreg == 0) { fail("sub-slice bound did not lower"); return { LoweredValue::Slice, 0, 0, st }; }
                hi = hv.vreg;
            } else hi = base_len;
            // 0 <= hi <= len, then 0 <= lo <= hi: unsigned compares against limit+1
            // (len and hi are <= INT64_MAX here, so +1 cannot wrap)
            auto check_le = [&](VReg idx, VReg limit_vreg, int64_t limit_imm) {
                if (limit_vreg == 0) { emit_bounds_check(idx, 0, limit_imm + 1, loc, true, lo, hi, base_len); return; }
                VReg lp1 = new_vreg(&type_i64());
                ThinInstr& ad = emit(ThinOp::Add, lp1, limit_vreg, 0, loc);
                ad.imm.i = 1; ad.meta.type = &type_i64(); ad.meta.width = 8;
                emit_bounds_check(idx, lp1, 0, loc, true, lo, hi, base_len);
            };
            if (v->hi) check_le(hi, base_slice ? base_len : 0, n);
            if (v->lo) check_le(lo, v->hi ? hi : (base_slice ? base_len : 0), n);
        }
        const Type* elem = st && st->elem ? st->elem.get() : nullptr;
        const int64_t esz = elem ? value_bytes(elem, ctx.structs) : 1;
        VReg off = lo;
        if (esz != 1) {
            off = new_vreg(&type_i64());
            ThinInstr& mu = emit(ThinOp::Mul, off, lo, const_i64(esz), loc);
            mu.meta.type = &type_i64(); mu.meta.width = 8;
        }
        VReg np = new_vreg(&type_i64());
        ThinInstr& ap = emit(ThinOp::Add, np, base_ptr, off, loc);
        ap.meta.type = &type_i64(); ap.meta.width = 8;
        VReg nl = new_vreg(&type_i64());
        ThinInstr& sb = emit(ThinOp::Sub, nl, hi, lo, loc);
        sb.meta.type = &type_i64(); sb.meta.width = 8;
        int32_t tmp = alloc_scoped(st);
        ThinInstr& sp = emit(ThinOp::StoreFrame, 0, np, 0, loc);
        sp.meta.frame_off = tmp; sp.meta.type = &type_i64(); sp.meta.width = 8;
        ThinInstr& sl = emit(ThinOp::StoreFrame, 0, nl, 0, loc);
        sl.meta.frame_off = tmp + 8; sl.meta.type = &type_i64(); sl.meta.width = 8;
        return load_scalar_local(tmp, st, loc);
    }
    if (auto* s = ast_as<const SizeofExpr*>(&ex)) {
        VReg v = new_vreg(&type_i64());
        ThinInstr& in = emit(ThinOp::ConstInt, v, 0, 0, loc);
        in.imm.i = int64_t(s->resolved); in.meta.type = &type_i64(); in.meta.width = 8;
        return { LoweredValue::Scalar, v, 0, &type_i64() };
    }
    if (auto* o = ast_as<const OffsetofExpr*>(&ex)) {
        VReg v = new_vreg(&type_i64());
        ThinInstr& in = emit(ThinOp::ConstInt, v, 0, 0, loc);
        in.imm.i = int64_t(o->resolved); in.meta.type = &type_i64(); in.meta.width = 8;
        return { LoweredValue::Scalar, v, 0, &type_i64() };
    }
    if (auto* al = ast_as<const ArrayLit*>(&ex)) {
        if (al->repeat) fail("internal: repeat array literal reached lowering");
        // slice-typed array literal (the only kind reaching eval): backing temp + MakeSlice
        const Type* at = al->ty;
        if (!at || !at->is_slice || !at->elem) {
            // a fixed-array literal is only lowered at its let/field init site
            fail("array literal in an unsupported position");
            return { LoweredValue::Slice, 0, 0, at };
        }
        const Type* elem_ty = at->elem.get();
        int32_t elem_sz = value_bytes(elem_ty, ctx.structs);
        uint32_t count = uint32_t(al->elements.size());
        int32_t back_off = alloc_arr_temp(elem_ty, count);
        for (size_t i = 0; i < al->elements.size(); ++i)
            store_value_to_frame(*al->elements[i], elem_ty, back_off + int32_t(i) * elem_sz, al->elements[i]->loc);
        VReg ptr = new_slice_vregs(at); VReg len = ptr + 1;
        ThinInstr& mk = emit(ThinOp::MakeSlice, ptr, 0, 0, loc);
        mk.meta.frame_off = back_off; mk.meta.len = int32_t(count); mk.meta.type = at; mk.meta.width = 8;
        ThinInstr& l = emit(ThinOp::ConstInt, len, 0, 0, loc);
        l.imm.i = int64_t(count); l.meta.type = &type_i64(); l.meta.width = 8;
        return home_slice({ LoweredValue::Slice, ptr, 0, at }, loc);  // K4
    }
    if (ast_as<const EnumAccessExpr*>(&ex)) {
        // sema rewrites EnumAccess to IntLit; handle defensively as a 0 constant
        VReg v = new_vreg(&type_i64());
        ThinInstr& in = emit(ThinOp::ConstInt, v, 0, 0, loc);
        in.imm.i = 0; in.meta.type = &type_i64(); in.meta.width = 8;
        return { LoweredValue::Scalar, v, 0, &type_i64() };
    }
    // StructLit: handled at its let-init site; if it reaches here as a value, materialize
    // into a temp and return an aggregate descriptor.
    if (auto* sl = ast_as<const StructLit*>(&ex)) {
        const Type* st = ex.ty;
        if (st && is_registered_struct_ty(st)) {
            int32_t off = acquire_value_temp(st);  // RC30: pooled
            store_value_to_frame(*sl, st, off, loc);
            return { LoweredValue::Aggregate, 0, off, st };
        }
        fail("struct literal of an unregistered struct type");
        return { LoweredValue::Aggregate, 0, 0, st };
    }
    // Defensive: any expression node sema did not classify (a future node
    // type, or an EnumAccessExpr that escaped the enum-access pre-pass) must
    // NOT silently lower to a zero/scratch vreg. Previously lower_expr fell
    // off the end returning a poison {Scalar, vreg=0} with no diagnostic, and
    // the IR emit would produce wrong code. Flag non_serializable so the
    // whole function falls back to the tree-walker (whose eval() has its own
    // defensive trap) instead of emitting a silent miscompile.
    non_serializable = true;
    non_serializable_reason =
        "unhandled expression node reached IR lowering; falling back to tree-walker";
    return { LoweredValue::Scalar, 0, 0, ex.ty };
}

// store an rvalue (lv) into an assignment target (Ident / IndexExpr / FieldExpr)
void ThinLowerer::store_to_target(const Expr& target, const LoweredValue& lv, Loc loc) {
    if (auto* id = ast_as<const Ident*>(&target)) {
        // #20 lambda capture write: if compiling a lambda fn + this name is a
        // capture, store through the env slot. by_ref: the env slot holds a
        // POINTER to the captured storage -> load the ptr, store the value
        // through [ptr] (mutates the original). by-value: store into the env
        // slot directly (defensive; sema marks by-value captures const).
        // Mirrors CG (codegen.cpp:3170-3240). v1: captures are scalars.
        // R10 / F28: a local (param / let) in scope shadows a capture.
        if (compiling_lambda && !locals.count(id->name)) {
            auto cit = lambda_captures.find(id->name);
            if (cit != lambda_captures.end()) {
                int32_t env_off = cit->second.offset;
                const Type* ct = cit->second.ty;
                bool by_ref = cit->second.by_ref;
                if (lv.kind != LoweredValue::Scalar || lv.vreg == 0) {
                    fail("capture assignment from a value with no scalar lowering");
                    return;
                }
                // load env_ptr from [frame + lambda_env_off]
                VReg env_ptr = new_vreg(&type_i64());
                ThinInstr& ep = emit(ThinOp::LoadFrame, env_ptr, 0, 0, loc);
                ep.meta.frame_off = lambda_env_off; ep.meta.type = &type_i64();
                ep.meta.width = 8;
                if (by_ref) {
                    // load the pointer from [env_ptr + env_off]
                    VReg ptr = new_vreg(&type_i64());
                    ThinInstr& pp = emit(ThinOp::LoadFrame, ptr, env_ptr, 0, loc);
                    pp.meta.field_off = env_off; pp.meta.type = &type_i64();
                    pp.meta.width = 8;
                    // store the value through [ptr + 0]
                    ThinInstr& s = emit(ThinOp::StoreAddr, 0, lv.vreg, ptr, loc);
                    s.meta.frame_off = 0; s.meta.type = ct;
                    s.meta.width = value_bytes(ct, ctx.structs);
                    if (ct && ct->is_float()) s.meta.is_f32 = (ct->prim == Prim::F32) ? 1 : 0;
                    return;
                }
                // by-value: store into [env_ptr + env_off]
                ThinInstr& s = emit(ThinOp::StoreAddr, 0, lv.vreg, env_ptr, loc);
                s.meta.frame_off = env_off; s.meta.type = ct;
                s.meta.width = value_bytes(ct, ctx.structs);
                if (ct && ct->is_float()) s.meta.is_f32 = (ct->prim == Prim::F32) ? 1 : 0;
                return;
            }
        }
        auto it = locals.find(id->name);
        if (it != locals.end()) {
            const Type* ty = local_type_of(id->name, target.ty);
            if (ctx.use_gc_env && byref_cell_locals.count(id->name)) {
                VReg cp = new_vreg(&type_i64());
                ThinInstr& ld = emit(ThinOp::LoadFrame, cp, 0, 0, loc);
                ld.meta.frame_off = it->second; ld.meta.type = &type_i64(); ld.meta.width = 8;
                Place p; p.kind = Place::Addr; p.off = 0; p.ty = ty; p.addr = cp; p.owner = cp; p.durable = true;
                store_place(p, lv, loc);
                return;
            }
            Place p; p.kind = Place::Frame; p.off = it->second;
            p.ty = ty;
            store_place(p, lv, loc);  // aggregates: CopyBytes; scalars: 8-byte slot store
            return;
        }
        int32_t goff = 0; const Type* gty = nullptr;
        if (resolve_global(id->name, goff, gty)) {
            Place p; p.kind = Place::Global; p.off = goff; p.ty = gty ? gty : target.ty;
            store_place(p, lv, loc);
            return;
        }
        fail("assignment to unresolved identifier '" + id->name + "'");
        return;
    }
    if (ast_as<const IndexExpr*>(&target) || ast_as<const FieldExpr*>(&target) ||
        ast_as<const DerefExpr*>(&target)) {
        // The value was lowered BEFORE the target's index expression; a slice
        // pair still in the result registers would be clobbered by it (K4).
        LoweredValue v = (lv.kind == LoweredValue::Slice) ? home_slice(lv, loc) : lv;
        Place p;
        if (!resolve_place(target, p, /*durable=*/is_by_value_aggregate(target.ty), /*for_store=*/true)) {
            // F13 / F98 / F122 / R6: never drop a store silently.
            fail("unsupported assignment target shape (not addressable storage)");
            return;
        }
        store_place(p, v, loc);
        return;
    }
    fail("unsupported assignment target");
}

// ─────────────── lower_call (mirrors CG::eval CallExpr + eval_struct_returning_call) ───────────────
LoweredValue ThinLowerer::lower_string_lit(const StringLit& lit, bool readonly_sink, Loc loc) {
    const uint32_t string_off = append_rodata(lit.baked_ptr, size_t(lit.baked_len));
    VReg ptr, len;
    // Allocate 16 contiguous bytes for {ptr, len} through alloc_env_temp
    // (the frame-size overflow check; a bare next_local_off bump skipped it).
    int32_t slice_slot = alloc_env_temp(16);
    // R16 (Fu@801): a script-visible literal slice is writable at the
    // language level (`s[0] = 120 as u8`), so it must never point at the
    // shared rodata: on the native JIT with string_xor_key == 0 rodata
    // sits in the sealed RX code page (a write faults the host), and in
    // the interpreter a write would persist into every later call. Copy
    // EVERY script-visible slice-valued literal into a per-use-site frame
    // buffer (StringDecrypt with key 0 is a plain copy). An unkeyed literal
    // that is immediately converted to a `string` handle or passed directly
    // to a slice_readonly native (never script-visible as a slice and never
    // written by the callee) keeps the direct rodata reference.
    const bool to_handle = lit.implicit_to_string && lit.to_string_native_fn;
    const bool keyed = lit.encrypted && lit.baked_key != 0;
    if (keyed || (!to_handle && !readonly_sink)) {
        const int32_t data_off = alloc_str_temp(lit.baked_len);
        ptr = new_slice_vregs(lit.ty); len = ptr + 1;
        ThinInstr& dec = emit(ThinOp::StringDecrypt, ptr, 0, 0, loc);
        dec.meta.data_temp_off = data_off;  // decrypted-data buffer
        dec.meta.frame_off = slice_slot;     // slice result slot
        dec.meta.addend = string_off;
        dec.meta.base_kind = AbsFixup::FunctionRodataBase;
        dec.meta.len = int32_t(lit.baked_len);
        dec.imm.i = keyed ? int64_t(lit.baked_key) : 0;  // the XOR key (0 = copy)
        dec.meta.type = lit.ty;
    } else {
        ptr = new_slice_vregs(lit.ty); len = ptr + 1;
        ThinInstr& p = emit(ThinOp::ConstStringRef, ptr, 0, 0, loc);
        p.meta.addend = string_off; p.meta.base_kind = AbsFixup::FunctionRodataBase;
        p.meta.len = int32_t(lit.baked_len); p.meta.type = lit.ty;
        p.meta.frame_off = slice_slot;  // frame-back the slice result
    }
    // implicit conversion to a `string` handle: chained CallNative(ptr, len) -> i64.
    if (lit.implicit_to_string && lit.to_string_native_fn) {
        const Type* ret_ty = lit.ty ? lit.ty : &type_i64();
        VReg res = new_vreg(ret_ty);
        // Frame-back the string handle result: a DepthCheck is emitted before
        // the next call (string_length etc.), which clobbers rax. Without a
        // frame slot, the handle is lost (load_int_vreg takes stale-rax).
        int32_t handle_slot = alloc_temp(&type_i64());
        ThinInstr in;
        in.op = ThinOp::CallNative;
        in.loc = loc;
        in.dst = res;
        in.args.push_back(ptr);
        in.args.push_back(len);
        in.arg_frame_offs.push_back(-1);
        in.arg_frame_offs.push_back(-1);
        if (const NativeSig* ssig = native_named(lit.to_string_native_name))
            for (const Type& p : ssig->params) in.arg_types.push_back(&p);
        else { in.arg_types.push_back(&type_i64()); in.arg_types.push_back(&type_i64()); }
        in.meta.native_name = lit.to_string_native_name;
        in.native_fn = lit.to_string_native_fn;
        in.ret_type = ret_ty;
        in.meta.type = ret_ty; in.meta.width = value_bytes(ret_ty, ctx.structs);
        in.meta.frame_off = handle_slot;  // pin_int_dst stores rax here
        emit_depth_check(loc);
        { in.tc_scope = cur_scope; cur_block().instrs.push_back(std::move(in)); }
        return { LoweredValue::Scalar, res, 0, ret_ty };
    }
    // Both ConstStringRef and StringDecrypt already write {ptr, len} to
    // slice_slot and define both vregs (ptr, ptr+1) on every backend.
    return { LoweredValue::Slice, ptr, 0, lit.ty, /*homed=*/true };
}

LoweredValue ThinLowerer::lower_call(const CallExpr& c, int32_t hidden_dest_off, VReg hidden_dest_vreg, Loc loc) {
    safety::DepthGuard guard(lower_depth, MAX_COMPILE_DEPTH, "thin_lower::lower_call");
    if (c.tc_lowered) fail("internal: typed-container call reached lowering unresolved");
    const Type* ret_ty = c.ty;
    bool ret_struct = ret_ty && is_by_value_aggregate(ret_ty);
    // F50 / K1: a lambda result is a 2-word {slot, env} pair exactly like a
    // slice {ptr, len} (both emitters return it in x0:x1 / rax:rdx), so it
    // takes the pair path: two consecutive vregs, homed into a 16-byte temp.
    bool ret_slice = ret_ty && (ret_ty->is_slice || ret_ty->is_lambda);

    // Build the operand plan (receiver first, then args), word-indexed.
    struct Operand { const Expr* e; const Type* ty; int32_t slot0; int words; bool is_struct; bool is_float; };
    std::vector<Operand> ops;
    int32_t next_slot = ret_struct ? 1 : 0;  // word 0 reserved for hidden ptr
    auto add_operand = [&](const Expr* oe) {
        const Type* t = oe->ty;
        int w = words_for_type(t, ctx.structs);
        bool is_struct = is_by_value_aggregate(t);
        bool is_float = t && t->is_float() && !is_struct;
        ops.push_back({oe, t, next_slot, w, is_struct, is_float});
        next_slot += w;
    };
    if (c.receiver) add_operand(c.receiver.get());
    for (auto& a : c.args) add_operand(a.get());
    (void)next_slot;

    // Build the call instr as a LOCAL (do not hold a reference into the block's
    // instrs vector across the arg-eval / guard / depth-check emits below — a
    // push may reallocate and dangle the reference). It is pushed ONCE at the end.
    ThinInstr in;
    in.op = ThinOp::CallScript;  // refined below
    in.loc = loc;

    // result vreg(s) allocated up front so arg-eval sub-calls can't reallocate past us.
    bool dest_is_private_temp = false;  // TC64: the dest is our own fresh temp
    if (ret_struct) {
        // hidden dest resolution
        if (hidden_dest_vreg != 0) {
            in.args.push_back(hidden_dest_vreg);
            in.arg_frame_offs.push_back(-1);
            in.arg_types.push_back(ret_ty);
        } else if (hidden_dest_off != 0) {
            in.args.push_back(0);  // sentinel
            in.arg_frame_offs.push_back(hidden_dest_off);
            in.arg_types.push_back(ret_ty);
        } else {
            // no dest provided (call used as a scalar expr value but returns a struct):
            // materialize into a fresh temp (RC30: pooled; the consumer releases it).
            int32_t temp_off = acquire_value_temp(ret_ty);
            dest_is_private_temp = true;
            in.args.push_back(0);
            in.arg_frame_offs.push_back(temp_off);
            in.arg_types.push_back(ret_ty);
            hidden_dest_off = temp_off;
        }
        in.dst = 0; in.meta.type = ret_ty;
    } else if (ret_slice) {
        VReg ptr = new_slice_vregs(ret_ty);
        in.dst = ptr; in.meta.type = ret_ty;
    } else if (!ret_ty || ret_ty->is_void()) {
        in.dst = 0; in.ret_type = ret_ty;
    } else {
        VReg res = new_vreg(ret_ty);
        in.dst = res; in.meta.type = ret_ty; in.meta.width = value_bytes(ret_ty, ctx.structs);
        if (ret_ty->is_float()) in.meta.is_f32 = (ret_ty->prim == Prim::F32) ? 1 : 0;
    }
    in.ret_type = ret_ty;

    // Pre-scan operands once for AssignExpr and view-exposed struct-Ident args
    // (follow-up (g)). When no relevant operand contains an AssignExpr, skip
    // collect_local_writes and FrameRanges copying; when no non-final operand
    // is a local view-exposed struct-Ident, skip later_calls as well.
    bool need_writes = false;
    bool need_calls = false;
    if (ops.size() > 1 || (c.is_lambda_call && !ops.empty())) {
        for (size_t i = c.is_lambda_call ? 0 : 1; i < ops.size(); ++i) {
            if (expr_has_assign(*ops[i].e)) { need_writes = true; break; }
        }
        for (size_t i = 0; i + 1 < ops.size(); ++i) {
            if (!ops[i].is_struct) continue;
            if (auto* id = ast_as<const Ident*>(ops[i].e)) {
                if (locals.count(id->name) && local_view_exposed(id->name)) {
                    need_calls = true;
                    break;
                }
            }
        }
    }
    // later_writes[i]: frame ranges of the locals operands i.. assign (index 0
    // is only populated for lambda calls, whose target runs before ops[0]).
    std::vector<FrameRanges> later_writes;
    if (need_writes) {
        later_writes.resize(ops.size() + 1);
        const size_t lo = c.is_lambda_call ? 0 : 1;
        for (size_t i = ops.size(); i-- > lo;) {
            later_writes[i] = later_writes[i + 1];
            collect_local_writes(*ops[i].e, later_writes[i]);
        }
    }
    std::vector<bool> later_calls;
    if (need_calls) {
        later_calls.assign(ops.size() + 1, false);
        for (size_t i = ops.size(); i-- > 1;) {
            later_calls[i] = later_calls[i + 1] || expr_has_call(*ops[i].e) ||
                             (need_writes && expr_writes_via_slice(*ops[i].e));
        }
    }
    const FrameRanges empty_ranges;

    // Red 6: lambda call (is_lambda_call). A lambda value is {slot, env_ptr};
    // the call prepends env_ptr as the hidden first arg (word 0) + dispatches
    // via the slot. Lower the lambda target → {slot_vreg, env_ptr_vreg}, then
    // prepend env_ptr as args[0] (or args[1] if ret_struct) and set src1 =
    // slot_vreg. The op is refined to CallIndirect below (the slot is a runtime
    // value, like a function handle); emit_call's CallIndirect path loads src1,
    // runs the guard, stashes the handle, + dispatches (via the keyed resolver
    // in keyed mode or the dispatch table in legacy mode). This reuses the
    // existing CallIndirect infrastructure — the only difference is the
    // prepended env_ptr arg.
    int32_t lambda_snap_tmp = 0; const Type* lambda_snap_ty = nullptr; size_t lambda_env_idx = 0;
    if (c.is_lambda_call) {
        // K4: home the {slot, env} pair (a lambda-returning call target would
        // otherwise sit in x0:x1 while the arguments are evaluated).
        LoweredValue lv0 = lower_expr(*c.lambda_target);
        if (need_writes && needs_root_snapshot(lv0, later_writes[0])) {
            lambda_snap_tmp = snapshot_store(lv0, loc);
            lambda_snap_ty = lv0.ty;
        }
        LoweredValue lv = home_slice(lv0, loc);
        lambda_env_idx = ret_struct ? 1 : 0;
        if (lv.kind != LoweredValue::Slice || lv.vreg == 0) {
            fail("lambda call target has no {slot, env} lowering");
            return { LoweredValue::Scalar, 0, 0, ret_ty };
        }
        VReg env_ptr_vreg = lv.vreg + 1;  // the second vreg (env_ptr)
        VReg slot_vreg = lv.vreg;          // the first vreg (slot)
        // Prepend env_ptr as the hidden first user arg. For ret_struct,
        // args[0] is already the hidden dest ptr; env_ptr goes at args[1].
        if (ret_struct) {
            in.args.insert(in.args.begin() + 1, env_ptr_vreg);
            in.arg_frame_offs.insert(in.arg_frame_offs.begin() + 1, -1);
            in.arg_types.insert(in.arg_types.begin() + 1, &type_i64());
        } else {
            in.args.insert(in.args.begin(), env_ptr_vreg);
            in.arg_frame_offs.insert(in.arg_frame_offs.begin(), -1);
            in.arg_types.insert(in.arg_types.begin(), &type_i64());
        }
        // Shift the ops' slot0 values up by 1 to account for env_ptr at word 0.
        for (auto& op : ops) op.slot0 += 1;
        // Set src1 = slot_vreg (the logical slot; the guard validates it in
        // emit_call's CallIndirect path).
        in.src1 = slot_vreg;
    }

    // For an indirect call: lower the target + guard BEFORE args (mirrors tree-walker).
    if (c.is_indirect) {
        LoweredValue ht = lower_expr(*c.indirect_target);
        if (ht.kind != LoweredValue::Scalar || ht.vreg == 0) {
            fail("indirect call target has no scalar handle lowering");
            return { LoweredValue::Scalar, 0, 0, ret_ty };
        }
        emit_call_target_guard(ht.vreg, loc);  // validates the handle (src1)
        in.src1 = ht.vreg;
    }

    // RC30: struct-argument value temps, released once the call (their sole
    // consumer: the callee gets a copy of the words) has been emitted.
    std::vector<int32_t> arg_value_temps;
    struct Snap { size_t arg_idx; int32_t tmp; const Type* ty; bool pair; };
    std::vector<Snap> snaps;
    std::vector<int32_t> copy_gc_words;  // GC words of pooled struct-arg copies: zeroed right after the call
    const NativeSig* call_nsig = c.is_native ? native_named(c.native_binding_name) : nullptr;
    const bool native_ro_slice = call_nsig && call_nsig->slice_readonly && !call_nsig->slice_written;
    size_t op_i = 0;
    // args
    for (auto& op : ops) {
        ++op_i;
        const FrameRanges& later = later_writes.empty() ? empty_ranges : later_writes[op_i];
        if (op.is_struct) {
            // struct-by-value: bare Ident (local/global) / StructLit / struct-returning Call.
            if (auto* id = ast_as<const Ident*>(op.e)) {
                auto it = locals.find(id->name);
                if (it != locals.end()) {
                    int32_t src = it->second;
                    const int32_t n = agg_size(op.ty);
                    if (n > 0 && (ranges_overlap(later, src, int64_t(src) + n) ||
                                  (!later_calls.empty() && later_calls[op_i] && local_view_exposed(id->name)))) {
                        int32_t temp_off = acquire_value_temp(op.ty);
                        copy_frame_frame(temp_off, src, n, op.e->loc);
                        arg_value_temps.push_back(temp_off);
                        if (ctx.use_gc_env) {
                            // The copy's GC words are roots. The slot is pooled and is
                            // released right after the call, so they are cleared
                            // right after the call (below), never via the
                            // statement-end list (N1: a pending offset would zero a
                            // re-acquired slot's new occupant; R1: a branch that
                            // skips the clear would retain the old object).
                            collect_gc_ref_offsets(op.ty, temp_off, ctx.structs, copy_gc_words);
                        }
                        src = temp_off;
                    }
                    in.args.push_back(0);
                    in.arg_frame_offs.push_back(src);
                    in.arg_types.push_back(op.ty);
                    continue;
                }
                int32_t goff = 0; const Type* gty = nullptr;
                if (resolve_global(id->name, goff, gty)) {
                    // copy global -> temp, use temp as the source
                    int32_t temp_off = acquire_value_temp(op.ty);  // RC30
                    copy_global_frame(temp_off, goff, agg_size(op.ty), op.e->loc);
                    arg_value_temps.push_back(temp_off);
                    if (ctx.use_gc_env) {
                        // R2-3: clear the pooled copy's GC words right after the call
                        // (same rule as the local struct-arg copy above).
                        collect_gc_ref_offsets(op.ty, temp_off, ctx.structs, copy_gc_words);
                    }
                    in.args.push_back(0);
                    in.arg_frame_offs.push_back(temp_off);
                    in.arg_types.push_back(op.ty);
                    continue;
                }
            }
            if (auto* sl = ast_as<const StructLit*>(op.e)) {
                int32_t temp_off = acquire_value_temp(op.ty);  // RC30
                store_value_to_frame(*sl, op.ty, temp_off, op.e->loc);
                in.args.push_back(0);
                in.arg_frame_offs.push_back(temp_off);
                in.arg_types.push_back(op.ty);
                arg_value_temps.push_back(temp_off);
                continue;
            }
            if (auto* al = ast_as<const ArrayLit*>(op.e)) {
                int32_t temp_off = acquire_value_temp(op.ty);  // RC30
                store_value_to_frame(*al, op.ty, temp_off, op.e->loc);
                in.args.push_back(0);
                in.arg_frame_offs.push_back(temp_off);
                in.arg_types.push_back(op.ty);
                arg_value_temps.push_back(temp_off);
                if (ctx.use_gc_env)
                    collect_gc_ref_offsets(op.ty, temp_off, ctx.structs, copy_gc_words);
                continue;
            }
            if (auto* call = ast_as<const CallExpr*>(op.e)) {
                int32_t temp_off = acquire_value_temp(op.ty);  // RC30
                lower_call(*call, temp_off, 0, op.e->loc);
                in.args.push_back(0);
                in.arg_frame_offs.push_back(temp_off);
                in.arg_types.push_back(op.ty);
                arg_value_temps.push_back(temp_off);
                continue;
            }
            // Any other by-value struct expression (field, element, ternary,
            // same-type cast) lowers to an Aggregate frame value: pass its
            // slot. Never the old {0, -1} placeholder (no source at all).
            LoweredValue sv = lower_expr(*op.e);
            if (!agg_ok(sv)) {
                fail("struct-by-value argument shape is not supported");
                return { LoweredValue::Scalar, 0, 0, ret_ty };
            }
            in.args.push_back(0);
            in.arg_frame_offs.push_back(sv.frame_off);
            in.arg_types.push_back(op.ty);
            arg_value_temps.push_back(sv.frame_off);  // released only if a pooled temp
        } else {
            LoweredValue av{};
            if (native_ro_slice && op.ty && op.ty->is_slice) {
                if (auto* slit = ast_as<const StringLit*>(op.e); slit && !slit->implicit_to_string)
                    av = lower_string_lit(*slit, /*readonly_sink=*/true, op.e->loc);
                else
                    av = lower_expr(*op.e);
            } else {
                av = lower_expr(*op.e);
            }
            if (needs_root_snapshot(av, later))
                snaps.push_back({in.args.size(), snapshot_store(av, op.e->loc), av.ty, av.kind == LoweredValue::Slice});
            if (op.words == 2) {
                // K4: every slice/lambda argument gets a 16-byte frame home so
                // evaluating the later arguments cannot clobber it.
                av = home_slice(av, op.e->loc);
                if (av.kind != LoweredValue::Slice || av.vreg == 0) {
                    fail("slice/lambda argument has no lowering");
                    return { LoweredValue::Scalar, 0, 0, ret_ty };
                }
                // slice: ptr, len
                in.args.push_back(av.vreg); in.arg_frame_offs.push_back(-1); in.arg_types.push_back(op.ty);
                in.args.push_back(av.vreg + 1); in.arg_frame_offs.push_back(-1); in.arg_types.push_back(&type_i64());
            } else {
                in.args.push_back(av.vreg); in.arg_frame_offs.push_back(-1); in.arg_types.push_back(op.ty);
            }
        }
    }

    for (const Snap& sn : snaps) {
        LoweredValue r = load_scalar_local(sn.tmp, sn.ty, loc);
        in.args[sn.arg_idx] = r.vreg;
        if (sn.pair) in.args[sn.arg_idx + 1] = r.vreg + 1;
    }
    if (lambda_snap_tmp != 0) {
        LoweredValue r = load_scalar_local(lambda_snap_tmp, lambda_snap_ty, loc);
        in.src1 = r.vreg;
        in.args[lambda_env_idx] = r.vreg + 1;
    }
    // TC64 (F69 HiddenAggregate residual): in keyed mode a script call can
    // land on the domain's PADDING target, which records the trap and RETURNS
    // without writing the hidden struct destination. The caller would then
    // read whatever the destination held (stale frame bytes, possibly forged
    // slice fields). Route the result through a private, zero-filled temp and
    // copy it to the real destination after the call. The real destination
    // may also be an argument's source slot (`q = pick(q)` passes q's slot
    // and writes q), so it is never zeroed in place. Legacy (unkeyed) calls
    // are unchanged.
    int32_t keyed_tmp = 0, keyed_dest_off = 0;
    VReg keyed_dest_vreg = 0;
    if (ret_struct && ctx.keyed_dispatch && !c.is_native && !c.cross_module_unresolved &&
        !in.args.empty() && !in.arg_frame_offs.empty()) {
        const int32_t n = agg_size(ret_ty);
        if (dest_is_private_temp) {
            zero_frame_bytes(hidden_dest_off, n, loc);  // our own fresh temp: no alias
        } else {
            keyed_tmp = acquire_value_temp(ret_ty);
            zero_frame_bytes(keyed_tmp, n, loc);
            if (in.args[0] != 0) keyed_dest_vreg = in.args[0];
            else keyed_dest_off = in.arg_frame_offs[0];
            in.args[0] = 0;
            in.arg_frame_offs[0] = keyed_tmp;
        }
    }

    // refine the op + stamp the target metadata, emit the depth check (gated),
    // then push the call instr (everything is populated, no further emits after).
    if (c.is_native) {
        in.op = ThinOp::CallNative;
        in.meta.native_name = c.native_binding_name;
        in.native_fn = c.native_fn;
        // Stamp the BINDING signature from the canonical NativeSig (looked up
        // by the binding name), NOT the AST operand types built above. The .em
        // native-binding signature is checked against the live NativeSig at
        // load time (em_loader.cpp signature mismatch), and the two can differ:
        // a slice param is ONE NativeSig param (slice<u8>) but TWO placement
        // words ({ptr,len}={i64,i64}) in args[], and a `string` handle operand
        // is i64+struct_name in the AST but plain i64 in the NativeSig. So the
        // binding must carry the canonical NativeSig params (one per logical
        // param), while args[]/arg_frame_offs[] keep the flattened placement
        // words. emit's placement loop consumes the slice's second vreg via the
        // is_slice ++i path and the struct-by-value sentinel via the v==0 &&
        // afo!=-1 path. Mirrors the tree-walker (codegen.cpp
        // emit_counted_named_native -> &sig->params). Skipped for struct-by-
        // ptr returns (the hidden dest occupies args[0]/arg_types[0]; that
        // ABI-experimental native shape is not shipped through .em IR).
        if (!ret_struct) {
            if (const NativeSig* nsig = native_named(c.native_binding_name)) {
                in.arg_types.clear();
                for (const Type& p : nsig->params) in.arg_types.push_back(&p);
            }
        }
        emit_depth_check(loc);
    } else if (!c.module_alias.empty()) {
        in.op = ThinOp::CallCrossModule;
        in.meta.mod_id = int32_t(c.cross_module_id);
        in.meta.slot = int32_t(c.cross_module_slot);
        in.meta.cross_module_target_mode = c.cross_module_target_mode;  // Red 7
        if (c.cross_module_unresolved) {
            // deferred trap (module/fn not registered) — mirrors emit_cross_module_call.
            // Seal the block with the Trap and continue in a fresh UNREACHABLE
            // block: instrs appended to the trapped block would run BEFORE its
            // terminator. The consumer gets a well-formed placeholder value.
            set_term_trap(uint8_t(TrapReason::None));
            new_and_enter();
            if (ret_struct) return { LoweredValue::Aggregate, 0, hidden_dest_off, ret_ty };
            if (!ret_ty || ret_ty->is_void()) return { LoweredValue::Scalar, 0, 0, ret_ty };
            if (ret_slice) {
                int32_t tmp = alloc_temp(ret_ty);
                for (int w = 0; w < 2; ++w) {
                    VReg zw = new_vreg(&type_i64());
                    ThinInstr& zi = emit(ThinOp::ConstInt, zw, 0, 0, loc);
                    zi.imm.i = 0; zi.meta.type = &type_i64(); zi.meta.width = 8;
                    ThinInstr& zs = emit(ThinOp::StoreFrame, 0, zw, 0, loc);
                    zs.meta.frame_off = tmp + 8 * w; zs.meta.type = &type_i64(); zs.meta.width = 8;
                }
                return load_scalar_local(tmp, ret_ty, loc);
            }
            VReg z = new_vreg(ret_ty);
            if (ret_ty->is_float()) {
                ThinInstr& zf = emit(ThinOp::ConstFloat, z, 0, 0, loc);
                zf.imm.f = 0.0; zf.meta.type = ret_ty;
                zf.meta.is_f32 = (ret_ty->prim == Prim::F32) ? 1 : 0; zf.meta.width = zf.meta.is_f32 ? 4 : 8;
            } else {
                ThinInstr& zi = emit(ThinOp::ConstInt, z, 0, 0, loc);
                zi.imm.i = 0; zi.meta.type = ret_ty; zi.meta.width = value_bytes(ret_ty, ctx.structs);
            }
            return { LoweredValue::Scalar, z, 0, ret_ty };
        }
        in.meta.base_kind = AbsFixup::ModuleRegistryBase;
        emit_depth_check(loc);
    } else if (c.is_indirect || c.is_lambda_call) {
        in.op = ThinOp::CallIndirect;
        in.meta.base_kind = AbsFixup::DispatchTableBase;
        emit_depth_check(loc);
    } else {
        in.op = ThinOp::CallScript;
        in.meta.slot = int32_t(c.script_slot);
        in.meta.base_kind = AbsFixup::DispatchTableBase;
        emit_depth_check(loc);
    }
    const VReg res_dst = in.dst;  // read before the move
    { in.tc_scope = cur_scope; cur_block().instrs.push_back(std::move(in)); }
    for (int32_t go : copy_gc_words) emit_zero_gc_slot(go, loc);
    if (keyed_tmp != 0) {
        // TC64: hand the (possibly still zero) result to the real destination.
        const int32_t n = agg_size(ret_ty);
        if (keyed_dest_vreg != 0) copy_frame_vptr(keyed_dest_vreg, keyed_tmp, n, loc);
        else                      copy_frame_frame(keyed_dest_off, keyed_tmp, n, loc);
        release_value_temp(keyed_tmp);
    }
    // RC30: the call consumed its struct-argument temps (never the result temp).
    for (int32_t t : arg_value_temps)
        if (!(ret_struct && t == hidden_dest_off)) release_value_temp(t);

    if (ret_struct)   return { LoweredValue::Aggregate, 0, hidden_dest_off, ret_ty };
    // K4: a slice/lambda result lives in the result registers only — home it.
    if (ret_slice)    return home_slice({ LoweredValue::Slice, res_dst, 0, ret_ty }, loc);
    if (!ret_ty || ret_ty->is_void()) return { LoweredValue::Scalar, 0, 0, ret_ty };
    return { LoweredValue::Scalar, res_dst, 0, ret_ty };
}

// ─────────────── lower_block / lower_stmt (mirrors CG::exec_block / exec_stmt) ───────────────
void ThinLowerer::lower_block(const Block& b) {
    safety::DepthGuard guard(lower_depth, MAX_COMPILE_DEPTH, "thin_lower::lower_block");
    auto saved_locals = locals;
    auto saved_types = local_types;
    auto saved_byref_cells = byref_cell_locals;
    CleanupScope scope;
    for (auto& s : b.stmts) {
        if (auto* ds = ast_as<const DeferStmt*>(s.get())) {
            auto it = defer_site_indices.find(ds);
            if (it != defer_site_indices.end()) scope.reached_sites.push_back(it->second);
        }
    }
    if (ctx.use_context_reg && !scope.reached_sites.empty()) {
        UnwindPadInfo pi = unwind_pad_info(b);
        scope.pad_stmt = pi.install_at;
        scope.repush = pi.repush;
    }
    cleanup_scopes.push_back(std::move(scope));
    // reset direct defer flags for this block (per-iteration for loops)
    if (!cleanup_scopes.back().reached_sites.empty()) {
        VReg zero = new_vreg(&type_i64());
        ThinInstr& z = emit(ThinOp::ConstInt, zero, 0, 0, b.stmts.empty() ? Loc{} : b.stmts.front()->loc);
        z.imm.i = 0; z.meta.type = &type_i64(); z.meta.width = 8;
        for (size_t site : cleanup_scopes.back().reached_sites) {
            ThinInstr& st = emit(ThinOp::StoreFrame, 0, zero, 0, Loc{});
            st.meta.frame_off = defer_sites[site].flag_offset; st.meta.type = &type_i64(); st.meta.width = 8;
        }
    }
    for (auto& s : b.stmts) {
        lower_stmt(*s);
        if (cur_block().term.kind == TermKind::None) flush_stmt_gc_temps(s->loc);
        else stmt_gc_temps.clear();
    }
    // The trailing cleanup runs on normal block fallthrough ONLY. If the block
    // already terminated (Return/Break/Continue/Trap), the terminator path ran
    // the cleanups via emit_cleanups_to — emitting again would overwrite the
    // block's terminator (emit_defer_site sets a Branch term) and re-run the
    // defer (the defer double-fire bug). The tree-walker emits this trailing
    // cleanup as dead code after a `ret` (unreachable); the IR cannot, because
    // a Block term is a single structured terminator, not a linear `ret`.
    // Skip when the current block already has a terminator.
    const bool block_open = cur_block().term.kind == TermKind::None;
    if (block_open)
        emit_cleanup_scope(cleanup_scopes.size() - 1, b.stmts.empty() ? Loc{} : b.stmts.back()->loc);
    if (cleanup_scopes.back().pad_bb != UINT32_MAX) {
        // GA-LANG-01: the unwind pad is popped after the block's own defers ran
        // (a throwing defer on the normal path still lands in the pad).
        if (block_open) {
            ThinInstr& pop = emit(ThinOp::CatchCleanup, 0, 0, 0, b.stmts.empty() ? Loc{} : b.stmts.back()->loc);
            pop.imm.i = 1; pop.meta.type = &type_i64(); pop.meta.width = 8;
        }
        --active_try_depth;
        handler_marks.pop_back();
        pending_pads.push_back({cleanup_scopes.back().pad_bb, cleanup_scopes.back().reached_sites,
                                cleanup_scopes.back().repush, active_try_depth, byref_cell_locals});
    }
    cleanup_scopes.pop_back();
    locals = std::move(saved_locals);
    local_types = std::move(saved_types);
    byref_cell_locals = std::move(saved_byref_cells);
}

void ThinLowerer::lower_stmt(const Stmt& s) {
    safety::DepthGuard guard(lower_depth, MAX_COMPILE_DEPTH, "thin_lower::lower_stmt");
    const Loc loc = s.loc;

    // static_assert produces NO codegen (sema resolved it fully: true ->
    // elided, false / non-const -> compile error that never reaches here).
    // Skip it before any dispatch so the IR lowering emits nothing for it.
    if (ast_as<const StaticAssertStmt*>(&s)) return;

    if (auto* ls = ast_as<const LetStmt*>(&s)) {
        if (ls->is_byref_cell && ctx.use_gc_env) {
            const Type* t = ls->init ? ls->init->ty : ls->ty.get();
            std::vector<uint32_t> cell_refs;
            if (t && t->is_gc_ref) cell_refs.push_back(0);
            int32_t off = alloc_temp(&type_i64());
            add_gc_ptr_slot(off);
            int32_t home = alloc_temp(&type_i64());
            add_gc_ptr_slot(home);
            VReg cp = emit_gc_alloc_obj(8, cell_refs, &type_i64(), home, loc);
            ThinInstr& sp = emit(ThinOp::StoreFrame, 0, cp, 0, loc);
            sp.meta.frame_off = off; sp.meta.type = &type_i64(); sp.meta.width = 8;
            if (ls->init) {
                LoweredValue iv = lower_expr(*ls->init);
                VReg cp2 = new_vreg(&type_i64());
                ThinInstr& ld = emit(ThinOp::LoadFrame, cp2, 0, 0, loc);
                ld.meta.frame_off = off; ld.meta.type = &type_i64(); ld.meta.width = 8;
                Place p; p.kind = Place::Addr; p.off = 0; p.ty = t; p.addr = cp2; p.durable = true;
                store_place(p, iv, loc);
            }
            locals.set(ls->name, off);
            local_types.set(ls->name, t);
            byref_cell_locals.insert(ls->name);
            if (!cleanup_scopes.empty())
                cleanup_scopes.back().gc_slots.push_back(off);
            emit_zero_gc_slot(home, loc);
            return;
        }
        // The new binding becomes visible only AFTER its initializer has been
        // lowered: in `let x = x + 1;` (inner scope) the initializer must read
        // the OUTER x. The slot is reserved under a hidden name first and the
        // name bound at the end (binding first made the initializer read the
        // new, still-uninitialized slot).
        auto reserve = [&](const Type* t) {
            // the hidden lets of a list or map statement (`__tc$...`) are pooled; a user's let never is
            if (share_slots && ls->name.compare(0, 5, "__tc$") == 0)
                return alloc_scoped(t);
            return alloc_temp(t);
        };
        auto bind = [&](int32_t off, const Type* t) {
            locals.set(ls->name, off);
            local_types.set(ls->name, t);
            if (ctx.use_gc_env && !cleanup_scopes.empty())
                collect_gc_ref_offsets(t, off, ctx.structs, cleanup_scopes.back().gc_slots);
        };
        if (!ls->init) {
            // no initializer: alloc + zero-fill the slot. Every chunk is an
            // EXACT-width store (F56): a trailing 4/2/1-byte chunk of a sub-8
            // or non-multiple-of-8 aggregate must not write past the slot.
            const Type* t = ls->ty.get();
            int32_t off = reserve(t);
            int32_t remaining = local_width_bytes(t, ctx.structs);
            int32_t cur = off;
            // Scalar / pair locals keep the established whole-slot 8-byte
            // stores (x86 regalloc may promote such a slot to a register, and
            // an exact-width store would bypass the promoted register); only a
            // by-value aggregate's packed bytes need exact-width chunks.
            const bool exact = is_by_value_aggregate(t);
            VReg zero = new_vreg(&type_i64());
            ThinInstr& z = emit(ThinOp::ConstInt, zero, 0, 0, loc); z.imm.i = 0; z.meta.type = &type_i64(); z.meta.width = 8;
            while (remaining > 0) {
                int32_t chunk = chunk_width(remaining);
                ThinInstr& st = emit(ThinOp::StoreFrame, 0, zero, 0, loc);
                st.meta.frame_off = cur; st.meta.width = chunk;
                st.meta.type = exact ? chunk_type(chunk) : &type_i64();
                if (exact) st.meta.field_off = 1;  // exact width
                cur += chunk; remaining -= chunk;
            }
            bind(off, t);
            return;
        }
        if (auto* slit = ast_as<const StructLit*>(ls->init.get())) {
            const Type* st = ls->init->ty;
            if (!is_registered_struct_ty(st)) {
                fail("struct literal of an unregistered struct type");
                return;
            }
            int32_t base_off = reserve(st);
            store_value_to_frame(*slit, st, base_off, loc);
            bind(base_off, st);
            return;
        }
        if (auto* alit = ast_as<const ArrayLit*>(ls->init.get())) {
            if (alit->repeat) fail("internal: repeat array literal reached lowering");
            const Type* at = ls->init->ty;
            const Type* elem_ty = at && at->elem ? at->elem.get() : nullptr;
            int32_t elem_sz = value_bytes(elem_ty, ctx.structs);
            if (at && at->array_len > 0) {
                int32_t base_off = reserve(at);
                store_value_to_frame(*alit, at, base_off, loc);
                bind(base_off, at);
            } else if (at && at->is_slice) {
                uint32_t count = uint32_t(alit->elements.size());
                int32_t back_off = alloc_arr_temp(elem_ty, count);
                for (size_t i = 0; i < alit->elements.size(); ++i)
                    store_value_to_frame(*alit->elements[i], elem_ty, back_off + int32_t(i) * elem_sz, alit->elements[i]->loc);
                int32_t slot_off = reserve(at);
                // ptr = lea [rbp+back_off]; len = count -> store into slice slot
                VReg ptr = new_vreg(&type_i64());
                ThinInstr& mk = emit(ThinOp::MakeSlice, ptr, 0, 0, loc);
                mk.meta.frame_off = back_off; mk.meta.len = int32_t(count); mk.meta.type = at; mk.meta.width = 8;
                ThinInstr& sp = emit(ThinOp::StoreFrame, 0, ptr, 0, loc);
                sp.meta.frame_off = slot_off; sp.meta.type = at; sp.meta.width = 8;
                VReg len = new_vreg(&type_i64());
                ThinInstr& l = emit(ThinOp::ConstInt, len, 0, 0, loc); l.imm.i = int64_t(count); l.meta.type = &type_i64(); l.meta.width = 8;
                ThinInstr& sl = emit(ThinOp::StoreFrame, 0, len, 0, loc);
                sl.meta.frame_off = slot_off + 8; sl.meta.type = &type_i64(); sl.meta.width = 8;
                bind(slot_off, at);
            } else {
                fail("array literal initializer of an unsupported type");
            }
            return;
        }
        if (auto* call = ast_as<const CallExpr*>(ls->init.get())) {
            const Type* ct = call->ty;
            if (is_by_value_aggregate(ct) && !call->elided) {
                int32_t off = reserve(ct);
                lower_call(*call, off, 0, loc);  // written through the hidden ptr
                bind(off, ct);
                return;
            }
        }
        const Type* t = ls->init->ty;
        if (is_by_value_aggregate(t)) {
            // K3: an aggregate initializer from any expression writes directly
            // into the new local's frame slot (avoids an extra temp copy for
            // globals, places, ternaries, etc.).
            int32_t off = reserve(t);
            store_value_to_frame(*ls->init, t, off, loc);
            bind(off, t);
            return;
        }
        LoweredValue v = lower_expr(*ls->init);
        int32_t off = reserve(t);
        if (is_pair_type(t)) {
            if (v.kind != LoweredValue::Slice || v.vreg == 0) {
                fail("slice/lambda initializer has no lowering");
                return;
            }
            LoweredValue sv = v; sv.ty = t;
            store_scalar_local(sv, off, loc);  // {ptr,len} / {slot,env}
        } else {
            store_scalar_local(v, off, loc);
        }
        bind(off, t);
        return;
    }
    if (auto* es = ast_as<const ExprStmt*>(&s)) {
        LoweredValue v = lower_expr(*es->expr);
        // RC30: a discarded aggregate value (`q = arr[i];` yields its source
        // temp, `mk();` its result temp) has no further use.
        if (v.kind == LoweredValue::Aggregate) release_value_temp(v.frame_off);
        return;
    }
    // #21 coroutines (plan_MACOS_ARM64.md Phase 8): yield lowers to a 1-arg
    // CallNative to __ember_coro_yield(i64) -> i64. The native performs the
    // cooperative context switch (ember_ctx_switch on Darwin / SwitchToFiber
    // on Windows); on resume it returns and the fn continues after this stmt.
    // Sema guarantees the enclosing fn is a coroutine + the yield value type
    // matches coroutine_yield_type (i64 for v1). A void yield (`yield;`)
    // passes 0. The native's i64 return is discarded (the value is stashed on
    // the coroutine, not returned through x0) — mirrors the tree-walker.
    if (auto* ys = ast_as<const YieldStmt*>(&s)) {
        VReg arg;
        if (ys->value) {
            LoweredValue vv = lower_expr(*ys->value);
            arg = vv.vreg;
        } else {
            arg = new_vreg(&type_i64());
            ThinInstr& z = emit(ThinOp::ConstInt, arg, 0, 0, loc);
            z.imm.i = 0; z.meta.type = &type_i64(); z.meta.width = 8;
        }
        // Resolve the __ember_coro_yield native (sema registered it via
        // ext_coroutine::register_natives). emit resolves by name too, so a
        // null fn_ptr is tolerable; stamping it avoids the emit-time lookup.
        void* yield_fn = nullptr;
        if (ctx.natives) {
            auto it = ctx.natives->find("__ember_coro_yield");
            if (it != ctx.natives->end()) yield_fn = it->second.fn_ptr;
        }
        VReg res = new_vreg(&type_i64());
        ThinInstr in;
        in.op = ThinOp::CallNative;
        in.loc = loc;
        in.dst = res;
        in.args.push_back(arg);
        in.arg_frame_offs.push_back(-1);
        in.arg_types.push_back(&type_i64());
        in.meta.native_name = "__ember_coro_yield";
        in.native_fn = yield_fn;
        in.ret_type = &type_i64();
        in.meta.type = &type_i64(); in.meta.width = 8;
        emit_depth_check(loc);
        { in.tc_scope = cur_scope; cur_block().instrs.push_back(std::move(in)); }
        // res (the native's discarded i64 return) is left unused — the value
        // was stashed on the coroutine by the native. Continue to the next stmt.
        return;
    }
    if (auto* ds = ast_as<const DeferStmt*>(&s)) {
        auto it = defer_site_indices.find(ds);
        if (it != defer_site_indices.end()) {
            DeferSite& site = defer_sites[it->second];
            site.locals_at_decl = locals;
            site.types_at_decl = local_types;
            // set the activation flag = 1
            VReg one = new_vreg(&type_i64());
            ThinInstr& o = emit(ThinOp::ConstInt, one, 0, 0, loc); o.imm.i = 1; o.meta.type = &type_i64(); o.meta.width = 8;
            ThinInstr& st = emit(ThinOp::StoreFrame, 0, one, 0, loc);
            st.meta.frame_off = site.flag_offset; st.meta.type = &type_i64(); st.meta.width = 8;
            site.lowered = true;
            // GA-LANG-01: first direct defer of a block whose later code can run
            // a script call installs the block's unwind pad.
            if (!cleanup_scopes.empty() && cleanup_scopes.back().pad_stmt == ds &&
                cleanup_scopes.back().pad_bb == UINT32_MAX) {
                uint32_t pad_bb = new_block();
                int32_t uoff = unwind_slot();
                ThinInstr& tcop = emit(ThinOp::TryCatch, 0, 0, 0, loc);
                tcop.meta.slot = int32_t(pad_bb);
                tcop.meta.frame_off = uoff;
                tcop.meta.type = &type_i64(); tcop.meta.width = 8;
                ++active_try_depth;
                handler_marks.push_back(cleanup_scopes.size());
                cleanup_scopes.back().pad_bb = pad_bb;
            }
        }
        return;
    }
    if (auto* dl = ast_as<const DeleteStmt*>(&s)) {
        Place p;
        const bool addressable = delete_target_addressable(*dl->expr);
        const bool durable = addressable && expr_may_collect(*dl->expr);
        const bool placed = addressable && resolve_place(*dl->expr, p, durable, /*for_store=*/true);
        if (addressable && !placed && !ast_as<const Ident*>(dl->expr.get())) {
            fail("unsupported 'delete' operand place");
            return;
        }
        VReg ptr = 0;
        if (placed) {
            LoweredValue pv = read_place(p, loc);
            if (pv.kind != LoweredValue::Scalar || pv.vreg == 0) { fail("'delete' operand did not lower"); return; }
            // One rooted slot per function: it is zeroed at every statement end, so
            // the deletes of a large function do not each grow the frame.
            if (delptr_off == 0) {
                auto saved_locals = locals; auto saved_types = local_types;
                delptr_off = alloc_temp(&type_i64());
                locals = std::move(saved_locals); local_types = std::move(saved_types);
            }
            const int32_t save_slot = delptr_off;
            if (ctx.use_gc_env) { add_gc_ptr_slot(save_slot); stmt_gc_temps.push_back(save_slot); }
            ThinInstr& sv = emit(ThinOp::StoreFrame, 0, pv.vreg, 0, loc);
            sv.meta.frame_off = save_slot; sv.meta.type = &type_i64(); sv.meta.width = 8;
            VReg z = new_vreg(dl->expr->ty ? dl->expr->ty : &type_i64());
            ThinInstr& zi = emit(ThinOp::ConstInt, z, 0, 0, loc);
            zi.imm.i = 0; zi.meta.type = dl->expr->ty ? dl->expr->ty : &type_i64(); zi.meta.width = 8;
            store_place(p, { LoweredValue::Scalar, z, 0, dl->expr->ty }, loc);
            ptr = new_vreg(&type_i64());
            ThinInstr& ld = emit(ThinOp::LoadFrame, ptr, 0, 0, loc);
            ld.meta.frame_off = save_slot; ld.meta.type = &type_i64(); ld.meta.width = 8;
        } else {
            LoweredValue pv = lower_expr(*dl->expr);
            if (pv.kind != LoweredValue::Scalar || pv.vreg == 0) return;
            ptr = pv.vreg;
        }
        emit_gc_delete_obj(ptr, loc);
        return;
    }
    if (auto* rs = ast_as<const ReturnStmt*>(&s)) {
        bool has_defers = has_active_cleanups();
        if (returns_struct_by_ptr()) {
            // struct-by-ptr return: write the struct through the incoming hidden ptr,
            // THEN run defers, THEN reload the hidden ptr (the hidden-ptr ABI returns it
            // in rax). The reload is AFTER cleanups so a defer can't clobber it (mirrors
            // the tree-walker's post-cleanup load_reg_mem(struct_ret_ptr_offset)).
            if (rs->value) {
                VReg hptr = new_vreg(&type_i64());
                ThinInstr& ld = emit(ThinOp::LoadFrame, hptr, 0, 0, loc);
                ld.meta.frame_off = struct_ret_ptr_offset; ld.meta.type = &type_i64(); ld.meta.width = 8;
                if (auto* id = ast_as<const Ident*>(rs->value.get())) {
                    auto lit = locals.find(id->name);
                    if (lit != locals.end()) {
                        copy_frame_vptr(hptr, lit->second, agg_size(f.ret.get()), loc);
                    } else {
                        int32_t goff = 0; const Type* gty = nullptr;
                        if (resolve_global(id->name, goff, gty))
                            copy_global_vptr(hptr, goff, agg_size(f.ret.get()), loc);
                        else {
                            fail("aggregate return of an unresolved identifier");
                            return;
                        }
                    }
                } else if (auto* call = ast_as<const CallExpr*>(rs->value.get())) {
                    lower_call(*call, 0, hptr, loc);  // hidden dest = the loaded ptr
                } else if (auto* sl = ast_as<const StructLit*>(rs->value.get())) {
                    int32_t temp_off = acquire_value_temp(f.ret.get());  // RC30
                    store_value_to_frame(*sl, f.ret.get(), temp_off, loc);
                    copy_frame_vptr(hptr, temp_off, agg_size(f.ret.get()), loc);
                    release_value_temp(temp_off);
                } else if (auto* al = ast_as<const ArrayLit*>(rs->value.get())) {
                    int32_t temp_off = acquire_value_temp(f.ret.get());  // RC30
                    store_value_to_frame(*al, f.ret.get(), temp_off, loc);
                    copy_frame_vptr(hptr, temp_off, agg_size(f.ret.get()), loc);
                    release_value_temp(temp_off);
                } else {
                    // K3: any other aggregate-valued expression (a field, an
                    // element, a ternary, a same-type cast) — copy its full
                    // value through the hidden pointer. Previously nothing was
                    // written and the caller read its uninitialized temp.
                    LoweredValue v = lower_expr(*rs->value);
                    if (!agg_ok(v)) {
                        fail("aggregate return value shape is not supported");
                        return;
                    }
                    copy_frame_vptr(hptr, v.frame_off, agg_size(f.ret.get()), loc);
                    release_value_temp(v.frame_off);  // RC30: copied out
                }
            }
            // If the return-value expression already terminated this block
            // (e.g. an unresolved cross-module call baked a Trap term), the
            // block is unreachable — the trap longjmps past defer cleanups,
            // matching the tree-walker's inline-trap semantics. Do not emit
            // cleanups or a Return term over the Trap.
            if (cur_block().term.kind != TermKind::None) return;
            if (has_defers) emit_cleanups_to(0, loc);
            emit_catch_unwind(0, loc);
            VReg ret = new_vreg(&type_i64());
            ThinInstr& ld = emit(ThinOp::LoadFrame, ret, 0, 0, loc);
            ld.meta.frame_off = struct_ret_ptr_offset; ld.meta.type = &type_i64(); ld.meta.width = 8;
            set_term_return(ret);
            return;
        }
        bool is_float_ret = f.ret && f.ret->is_float();
        // F50 / K1: a lambda return is a {slot, env} pair like a slice.
        bool is_slice_ret = f.ret && (f.ret->is_slice || f.ret->is_lambda);
        LoweredValue rv;
        if (rs->value) rv = lower_expr(*rs->value);
        if (rs->value && cur_block().term.kind == TermKind::None) {
            if (rv.kind == LoweredValue::Aggregate || is_by_value_aggregate(f.ret.get())) {
                fail("by-value fixed-array/aggregate return is not supported");
                return;
            }
            if (is_slice_ret && (rv.kind != LoweredValue::Slice || rv.vreg == 0)) {
                fail("slice/lambda return value has no lowering");
                return;
            }
            if (!is_slice_ret && rv.vreg == 0 && f.ret && !f.ret->is_void()) {
                fail("return value has no lowering");
                return;
            }
        }
        // If the return-value expression already terminated this block (e.g. an
        // unresolved cross-module call baked a Trap term), the block is
        // unreachable — skip the defer cleanups + Return term (the trap
        // longjmps past the cleanups, matching the tree-walker inline-trap).
        if (cur_block().term.kind != TermKind::None) return;
        if (has_defers && rs->value) {
            // The tree-walker stashes the return value(s) across defer cleanup (a defer's
            // expression may clobber rax/xmm0/rdx). In the IR we Move the return vregs into
            // fresh stable vregs BEFORE cleanups, run cleanups, then Return the saved ones.
            // CRITICAL: the save vregs MUST be frame-backed (a Move dst with no frame_off
            // is lost — emit_arm64's Move stores to meta.frame_off). Allocate a frame
            // slot for the saved value + set the Move's frame_off so it persists across
            // the cleanup calls (which clobber the return registers). plan_MACOS_ARM64.md
            // Phase 6e: this fixed return_slice_defer (slice return + defer SIGSEGV).
            VReg save_v = 0;
            if (is_slice_ret) {
                int32_t slot = alloc_temp(rv.ty ? rv.ty : &type_i64());
                save_v = new_vreg(rv.ty);
                VReg save_len = new_vreg(&type_i64());
                ThinInstr& m1 = emit(ThinOp::Move, save_v, rv.vreg, 0, loc); m1.meta.type = rv.ty; m1.meta.width = 8; m1.meta.frame_off = slot;
                ThinInstr& m2 = emit(ThinOp::Move, save_len, rv.vreg + 1, 0, loc); m2.meta.type = &type_i64(); m2.meta.width = 8; m2.meta.frame_off = slot + 8;
                (void)save_len;  // slice len = save_v+1 (consecutive vregs, slice convention)
            } else {
                int32_t slot = alloc_temp(rv.ty ? rv.ty : &type_i64());
                save_v = new_vreg(rv.ty);
                ThinInstr& m = emit(ThinOp::Move, save_v, rv.vreg, 0, loc);
                m.meta.type = rv.ty; m.meta.width = value_bytes(rv.ty, ctx.structs);
                m.meta.frame_off = slot;
                if (is_float_ret) m.meta.is_f32 = (rv.ty && rv.ty->prim == Prim::F32) ? 1 : 0;
            }
            emit_cleanups_to(0, loc);
            emit_catch_unwind(0, loc);
            set_term_return(save_v);
            return;
        }
        if (has_defers) emit_cleanups_to(0, loc);
        emit_catch_unwind(0, loc);
        set_term_return(rs->value ? rv.vreg : 0);
        return;
    }
    if (auto* first = ast_as<const IfStmt*>(&s)) {
        // The whole else-if chain in one loop (else_if_next), emitting exactly
        // what the recursive form did. There, an else-if link's else block
        // went through lower_block: save locals/local_types, push a
        // CleanupScope, lower the next arm, run that scope's fall-through
        // cleanup, pop, restore. For a link that scope is always EMPTY (its
        // only statement is the next arm, not a DeferStmt), so it emits
        // nothing, and every reader of cleanup_scopes (emit_cleanups_to,
        // has_active_cleanups, a loop's recorded cleanup_depth, which shifts
        // together with the current depth) skips empty scopes: it is not
        // pushed here. The nested restores emitted nothing either, and the
        // outermost one wins, so ONE snapshot taken at the first link is
        // restored after the joins. Each link's join block (end_bb) is kept
        // in `end_bbs` and joined innermost-first after the last arm. Block
        // numbering and the emitted IR are unchanged; the recursion depth
        // (two levels per arm), the per-link locals copies and the per-link
        // cleanup-scope growth (which made every return in arm k walk k
        // scopes) are gone.
        std::vector<uint32_t> end_bbs;
        LocalOffsets chain_saved_locals;
        LocalTypes chain_saved_types;
        const IfStmt* is = first;
        Loc arm_loc = loc;
        for (;;) {
            LoweredValue cond = lower_expr(*is->cond);
            std::vector<int32_t> cond_gc = std::move(stmt_gc_temps);
            stmt_gc_temps.clear();
            auto flush_cond_gc = [&]() {
                if (!ctx.use_gc_env || cond_gc.empty()) return;
                for (int32_t off : cond_gc) emit_zero_gc_slot(off, arm_loc);
            };
            VReg zero = new_vreg(is->cond->ty);
            ThinInstr& z = emit(ThinOp::ConstInt, zero, 0, 0, arm_loc); z.imm.i = 0; z.meta.type = is->cond->ty; z.meta.width = value_bytes(is->cond->ty, ctx.structs);
            VReg cbool = new_vreg(&type_bool());
            ThinInstr& cb = emit(ThinOp::Cmp, cbool, cond.vreg, zero, arm_loc);
            cb.meta.cmp = 0; cb.meta.type = is->cond->ty; cb.meta.width = value_bytes(is->cond->ty, ctx.structs);
            cb.meta.is_unsigned = (is->cond->ty && is->cond->ty->is_uint()) ? 1 : 0;
            uint32_t then_bb = new_block(), else_bb = new_block();
            set_term_branch(cbool, else_bb, then_bb);  // cond==0 -> else, else then
            // then_bb
            enter_block(then_bb);
            flush_cond_gc();
            lower_block(is->then_b);
            if (!is->has_else) {
                if (cur_block().term.kind == TermKind::None) set_term_jmp(else_bb);
                // else_bb falls through as the join
                enter_block(else_bb);
                flush_cond_gc();
                break;
            }
            uint32_t end_bb = new_block();
            if (cur_block().term.kind == TermKind::None) set_term_jmp(end_bb);
            // else_bb
            enter_block(else_bb);
            flush_cond_gc();
            const IfStmt* next = else_if_next(*is);
            if (!next) {
                lower_block(is->else_b);
                if (cur_block().term.kind == TermKind::None) set_term_jmp(end_bb);
                enter_block(end_bb);
                break;
            }
            // lower_block(is->else_b) prologue for the link (see above).
            if (end_bbs.empty()) {
                chain_saved_locals = locals;
                chain_saved_types = local_types;
            }
            end_bbs.push_back(end_bb);
            is = next;
            arm_loc = next->loc;
        }
        // Each link's join, innermost first (the recursive form's code after
        // lower_block(else_b)), then the outermost link's locals restore.
        for (size_t i = end_bbs.size(); i-- > 0; ) {
            if (cur_block().term.kind == TermKind::None) set_term_jmp(end_bbs[i]);
            enter_block(end_bbs[i]);
        }
        if (!end_bbs.empty()) {
            locals = std::move(chain_saved_locals);
            local_types = std::move(chain_saved_types);
        }
        return;
    }
    if (auto* ws = ast_as<const WhileStmt*>(&s)) {
        uint32_t top = new_block(), body_bb = new_block(), latch = new_block(), exit_bb = new_block();
        if (cur_block().term.kind == TermKind::None) set_term_jmp(top);
        // top: cond
        enter_block(top);
        std::vector<int32_t> cond_gc;
        {
            LoweredValue cond = lower_expr(*ws->cond);
            cond_gc = std::move(stmt_gc_temps);
            stmt_gc_temps.clear();
            VReg zero = new_vreg(ws->cond->ty);
            ThinInstr& z = emit(ThinOp::ConstInt, zero, 0, 0, loc); z.imm.i = 0; z.meta.type = ws->cond->ty; z.meta.width = value_bytes(ws->cond->ty, ctx.structs);
            VReg cbool = new_vreg(&type_bool());
            ThinInstr& cb = emit(ThinOp::Cmp, cbool, cond.vreg, zero, loc);
            cb.meta.cmp = 0; cb.meta.type = ws->cond->ty; cb.meta.width = value_bytes(ws->cond->ty, ctx.structs);
            cb.meta.is_unsigned = (ws->cond->ty && ws->cond->ty->is_uint()) ? 1 : 0;
            set_term_branch(cbool, exit_bb, body_bb);  // cond==0 -> exit, else body
        }
        // body_bb: body, then latch
        enter_block(body_bb);
        if (ctx.use_gc_env) for (int32_t off : cond_gc) emit_zero_gc_slot(off, loc);
        {
            loops.push_back({latch, exit_bb, false, cleanup_scopes.size(), active_try_depth});
            lower_block(ws->body);
            loops.pop_back();
            if (cur_block().term.kind == TermKind::None) set_term_jmp(latch);
        }
        // latch: budget back-edge, then jmp top
        enter_block(latch);
        emit_budget_check(loop_latch_cost(ws->body, ws->cond.get(), nullptr), loc);
        set_term_jmp(top);
        // exit_bb: continue
        enter_block(exit_bb);
        if (ctx.use_gc_env) for (int32_t off : cond_gc) emit_zero_gc_slot(off, loc);
        return;
    }
    if (auto* ds = ast_as<const DoWhileStmt*>(&s)) {
        uint32_t body_bb = new_block(), cond_bb = new_block(), exit_bb = new_block();
        if (cur_block().term.kind == TermKind::None) set_term_jmp(body_bb);
        enter_block(body_bb);
        {
            loops.push_back({cond_bb, exit_bb, false, cleanup_scopes.size(), active_try_depth});
            lower_block(ds->body);
            loops.pop_back();
            if (cur_block().term.kind == TermKind::None) set_term_jmp(cond_bb);
        }
        enter_block(cond_bb);
        std::vector<int32_t> cond_gc;
        {
            LoweredValue cond = lower_expr(*ds->cond);
            cond_gc = std::move(stmt_gc_temps);
            stmt_gc_temps.clear();
            VReg zero = new_vreg(ds->cond->ty);
            ThinInstr& z = emit(ThinOp::ConstInt, zero, 0, 0, loc); z.imm.i = 0; z.meta.type = ds->cond->ty; z.meta.width = value_bytes(ds->cond->ty, ctx.structs);
            VReg cbool = new_vreg(&type_bool());
            ThinInstr& cb = emit(ThinOp::Cmp, cbool, cond.vreg, zero, loc);
            cb.meta.cmp = 0; cb.meta.type = ds->cond->ty; cb.meta.width = value_bytes(ds->cond->ty, ctx.structs);
            cb.meta.is_unsigned = (ds->cond->ty && ds->cond->ty->is_uint()) ? 1 : 0;
            // cond==0 -> exit; else body (back edge). Budget charged on the taken back edge,
            // so emit it in a tiny latch block BETWEEN cond-true and body (mirrors the
            // tree-walker: budget check, then jmp body).
            uint32_t latch = new_block();
            set_term_branch(cbool, exit_bb, latch);
            enter_block(latch);
            if (ctx.use_gc_env) for (int32_t off : cond_gc) emit_zero_gc_slot(off, loc);
            emit_budget_check(loop_latch_cost(ds->body, ds->cond.get(), nullptr), loc);
            set_term_jmp(body_bb);
        }
        enter_block(exit_bb);
        if (ctx.use_gc_env) for (int32_t off : cond_gc) emit_zero_gc_slot(off, loc);
        return;
    }
    if (auto* fs = ast_as<const ForStmt*>(&s)) {
        auto saved_locals = locals;
        auto saved_types = local_types;
        if (fs->init) lower_stmt(*fs->init);
        uint32_t cond_top = new_block(), body_bb = new_block(), step_bb = new_block(), end_bb = new_block();
        if (cur_block().term.kind == TermKind::None) set_term_jmp(cond_top);
        enter_block(cond_top);
        std::vector<int32_t> cond_gc;
        {
            if (fs->cond) {
                LoweredValue cond = lower_expr(*fs->cond);
                cond_gc = std::move(stmt_gc_temps);
                stmt_gc_temps.clear();
                VReg zero = new_vreg(fs->cond->ty);
                ThinInstr& z = emit(ThinOp::ConstInt, zero, 0, 0, loc); z.imm.i = 0; z.meta.type = fs->cond->ty; z.meta.width = value_bytes(fs->cond->ty, ctx.structs);
                VReg cbool = new_vreg(&type_bool());
                ThinInstr& cb = emit(ThinOp::Cmp, cbool, cond.vreg, zero, loc);
                cb.meta.cmp = 0; cb.meta.type = fs->cond->ty; cb.meta.width = value_bytes(fs->cond->ty, ctx.structs);
                cb.meta.is_unsigned = (fs->cond->ty && fs->cond->ty->is_uint()) ? 1 : 0;
                set_term_branch(cbool, end_bb, body_bb);
            } else {
                set_term_jmp(body_bb);
            }
        }
        enter_block(body_bb);
        if (ctx.use_gc_env) for (int32_t off : cond_gc) emit_zero_gc_slot(off, loc);
        {
            loops.push_back({step_bb, end_bb, false, cleanup_scopes.size(), active_try_depth});
            lower_block(fs->body);
            loops.pop_back();
            if (cur_block().term.kind == TermKind::None) set_term_jmp(step_bb);
        }
        enter_block(step_bb);
        {
            if (fs->step) {
                lower_expr(*fs->step);
                flush_stmt_gc_temps(loc);
            }
            emit_budget_check(loop_latch_cost(fs->body, fs->cond.get(), fs->step.get()), loc);
            set_term_jmp(cond_top);
        }
        enter_block(end_bb);
        if (ctx.use_gc_env) for (int32_t off : cond_gc) emit_zero_gc_slot(off, loc);
        locals = std::move(saved_locals);
        local_types = std::move(saved_types);
        return;
    }
    if (auto* fe = ast_as<const ForEachStmt*>(&s)) {
        // for (x in iter) { body } — desugars to a while loop (mirrors CG::exec_stmt
        // ForEachStmt at line ~4668). Two iterable kinds:
        //   - array<T> handle (fe->array_elem_ty set): array_length(h) +
        //     array_get_*(h, i) natives.
        //   - slice T[] (no array_elem_ty): ptr+len indexing via IndexAddr.
        // Both share the loop shape: alloc (handle|ptr)/len/idx/var frame slots,
        // eval the iterable, i=0; while (i < len) { x = elem[i]; body; i++; }.
        if (fe->array_elem_ty) {
            // ---- array-handle for-each ----
            const Type* elem_ty = fe->array_elem_ty;
            const bool generic_iter = !fe->len_native.empty();  // Map/Host descriptor natives
            const char* get_name = generic_iter ? fe->get_native.c_str() :
                (elem_ty->prim == Prim::U8)  ? "array_get_u8"  :
                (elem_ty->prim == Prim::F32) ? "array_get_f32" :
                /* I64 default */              "array_get_i64";
            const char* len_name_n = generic_iter ? fe->len_native.c_str() : "array_length";
            // Look up the native fn ptrs from ctx.natives (the array extension
            // registers array_length + array_get_* together). The emit resolves
            // by name too (resolve_native_ptr), so a null fn_ptr is tolerable;
            // stamping it avoids a name lookup at emit time.
            void* len_fn = nullptr; void* get_fn = nullptr;
            if (ctx.natives) {
                auto lk = ctx.natives->find(len_name_n);
                if (lk != ctx.natives->end()) len_fn = lk->second.fn_ptr;
                auto gk = ctx.natives->find(get_name);
                if (gk != ctx.natives->end()) get_fn = gk->second.fn_ptr;
            }
            // The loop variable is scoped to the loop (restored at exit) and
            // bound only AFTER the iterable is evaluated (`for (x in x)` reads
            // the outer x).
            auto fe_saved_locals = locals;
            auto fe_saved_types = local_types;
            int32_t h_off   = alloc_temp(&type_i64());
            int32_t len_off = alloc_temp(&type_i64());
            int32_t idx_off = alloc_temp(&type_i64());
            // Evaluate the iterable -> the i64 array handle; store to h_off.
            LoweredValue iter_v = lower_expr(*fe->iter);
            store_scalar_local(iter_v, h_off, loc);
            int32_t var_off = alloc_local(fe->var, elem_ty);
            // len = array_length(h). CallNative(h) -> i64.
            {
                VReg h = new_vreg(&type_i64());
                ThinInstr& ld = emit(ThinOp::LoadFrame, h, 0, 0, loc);
                ld.meta.frame_off = h_off; ld.meta.type = &type_i64(); ld.meta.width = 8;
                VReg len_res = new_vreg(&type_i64());
                ThinInstr in;
                in.op = ThinOp::CallNative;
                in.loc = loc;
                in.dst = len_res;
                in.args.push_back(h);
                in.arg_frame_offs.push_back(-1);
                in.arg_types.push_back(&type_i64());
                in.meta.native_name = len_name_n;
                in.native_fn = len_fn;
                in.ret_type = &type_i64();
                in.meta.type = &type_i64(); in.meta.width = 8;
                emit_depth_check(loc);
                { in.tc_scope = cur_scope; cur_block().instrs.push_back(std::move(in)); }
                ThinInstr& st = emit(ThinOp::StoreFrame, 0, len_res, 0, loc);
                st.meta.frame_off = len_off; st.meta.type = &type_i64(); st.meta.width = 8;
            }
            // i = 0.
            {
                VReg zero = new_vreg(&type_i64());
                ThinInstr& z = emit(ThinOp::ConstInt, zero, 0, 0, loc); z.imm.i = 0; z.meta.type = &type_i64(); z.meta.width = 8;
                ThinInstr& st = emit(ThinOp::StoreFrame, 0, zero, 0, loc);
                st.meta.frame_off = idx_off; st.meta.type = &type_i64(); st.meta.width = 8;
            }
            uint32_t top = new_block(), body_bb = new_block(), latch = new_block(), exit_bb = new_block();
            if (cur_block().term.kind == TermKind::None) set_term_jmp(top);
            // top: while (i < len)
            enter_block(top);
            {
                VReg idx = new_vreg(&type_i64());
                ThinInstr& li = emit(ThinOp::LoadFrame, idx, 0, 0, loc);
                li.meta.frame_off = idx_off; li.meta.type = &type_i64(); li.meta.width = 8;
                VReg len = new_vreg(&type_i64());
                ThinInstr& ll = emit(ThinOp::LoadFrame, len, 0, 0, loc);
                ll.meta.frame_off = len_off; ll.meta.type = &type_i64(); ll.meta.width = 8;
                VReg cond = new_vreg(&type_bool());
                ThinInstr& c = emit(ThinOp::Cmp, cond, idx, len, loc);
                c.meta.cmp = 2;  // Lt
                c.meta.type = &type_i64(); c.meta.width = 8;
                c.meta.is_unsigned = 1;  // idx/len are non-negative; unsigned lt
                set_term_branch(cond, body_bb, exit_bb);  // i<len -> body, else exit
            }
            // body_bb: x = array_get_*(h, i); lower body
            enter_block(body_bb);
            {
                VReg h = new_vreg(&type_i64());
                ThinInstr& ld = emit(ThinOp::LoadFrame, h, 0, 0, loc);
                ld.meta.frame_off = h_off; ld.meta.type = &type_i64(); ld.meta.width = 8;
                VReg idx = new_vreg(&type_i64());
                ThinInstr& li = emit(ThinOp::LoadFrame, idx, 0, 0, loc);
                li.meta.frame_off = idx_off; li.meta.type = &type_i64(); li.meta.width = 8;
                const Type* ret_ty = elem_ty;
                VReg res = new_vreg(ret_ty);
                ThinInstr in;
                in.op = ThinOp::CallNative;
                in.loc = loc;
                in.dst = res;
                in.args.push_back(h);
                in.args.push_back(idx);
                in.arg_frame_offs.push_back(-1);
                in.arg_frame_offs.push_back(-1);
                in.arg_types.push_back(&type_i64());
                in.arg_types.push_back(&type_i64());
                in.meta.native_name = get_name;
                in.native_fn = get_fn;
                in.ret_type = ret_ty;
                in.meta.type = ret_ty; in.meta.width = value_bytes(ret_ty, ctx.structs);
                if (ret_ty->is_float()) in.meta.is_f32 = (ret_ty->prim == Prim::F32) ? 1 : 0;
                emit_depth_check(loc);
                { in.tc_scope = cur_scope; cur_block().instrs.push_back(std::move(in)); }
                LoweredValue elem_lv{ LoweredValue::Scalar, res, 0, ret_ty };
                store_scalar_local(elem_lv, var_off, loc);
                loops.push_back({latch, exit_bb, false, cleanup_scopes.size(), active_try_depth});
                lower_block(fe->body);
                loops.pop_back();
                if (cur_block().term.kind == TermKind::None) set_term_jmp(latch);
            }
            // latch: i = i + 1; budget back-edge; jmp top
            enter_block(latch);
            {
                VReg idx = new_vreg(&type_i64());
                ThinInstr& li = emit(ThinOp::LoadFrame, idx, 0, 0, loc);
                li.meta.frame_off = idx_off; li.meta.type = &type_i64(); li.meta.width = 8;
                VReg one = new_vreg(&type_i64());
                ThinInstr& o = emit(ThinOp::ConstInt, one, 0, 0, loc); o.imm.i = 1; o.meta.type = &type_i64(); o.meta.width = 8;
                VReg inc = new_vreg(&type_i64());
                ThinInstr& a = emit(ThinOp::Add, inc, idx, one, loc);
                a.meta.type = &type_i64(); a.meta.width = 8;
                ThinInstr& st = emit(ThinOp::StoreFrame, 0, inc, 0, loc);
                st.meta.frame_off = idx_off; st.meta.type = &type_i64(); st.meta.width = 8;
                emit_budget_check(cost_add(block_cost(fe->body), foreach_elem_cost(*fe)), loc);
                set_term_jmp(top);
            }
            enter_block(exit_bb);
            locals = std::move(fe_saved_locals);
            local_types = std::move(fe_saved_types);
            return;
        }
        // ---- slice for-each ----
        // The iter is a slice {ptr, len}; x gets the element at [ptr + idx*esz].
        // The slice is stored as a contiguous 16-byte {ptr,len} frame slot so the
        // StoreFrame/LoadFrame slice path (meta.type = slice) is used — the
        // MakeSlice/ViewExpr result lives in {x0,x1} and is NOT frame-backed, so
        // storing it requires the slice-aware StoreFrame (a no-op load_slice_vreg
        // that trusts {x0,x1}), not a plain i64 StoreFrame (which would try to
        // reload ptr from x9 = garbage).
        const Type* iter_ty = fe->iter->ty;
        const Type* elem_ty = iter_ty && iter_ty->elem ? iter_ty->elem.get() : nullptr;
        int32_t esz = value_bytes(elem_ty, ctx.structs);
        if (esz <= 0) esz = 8;
        if (!iter_ty || !iter_ty->is_slice || !elem_ty) {
            // sema only admits slices / array<T> handles here; anything else
            // (a fixed array, a scalar) has no {ptr,len} to iterate.
            fail("for-each over a value that is not a slice");
            return;
        }
        // The loop variable is scoped to the loop and bound only AFTER the
        // iterable is evaluated (`for (x in x)` reads the outer x).
        auto fe_saved_locals = locals;
        auto fe_saved_types = local_types;
        // Evaluate the iterable -> {ptr, len}; store the slice to slice_off.
        LoweredValue iter_v = lower_expr(*fe->iter);
        if (iter_v.kind != LoweredValue::Slice || iter_v.vreg == 0) {
            fail("for-each iterable has no slice lowering");
            return;
        }
        int32_t slice_off = alloc_temp(iter_ty);  // 16-byte {ptr,len}
        store_scalar_local(iter_v, slice_off, loc);  // stores {ptr@off, len@off+8}
        int32_t idx_off = alloc_temp(&type_i64());
        int32_t var_off = alloc_local(fe->var, elem_ty);
        // i = 0.
        {
            VReg zero = new_vreg(&type_i64());
            ThinInstr& z = emit(ThinOp::ConstInt, zero, 0, 0, loc); z.imm.i = 0; z.meta.type = &type_i64(); z.meta.width = 8;
            ThinInstr& st = emit(ThinOp::StoreFrame, 0, zero, 0, loc);
            st.meta.frame_off = idx_off; st.meta.type = &type_i64(); st.meta.width = 8;
        }
        uint32_t top = new_block(), body_bb = new_block(), latch = new_block(), exit_bb = new_block();
        if (cur_block().term.kind == TermKind::None) set_term_jmp(top);
        // top: while (i < len)
        enter_block(top);
        {
            VReg idx = new_vreg(&type_i64());
            ThinInstr& li = emit(ThinOp::LoadFrame, idx, 0, 0, loc);
            li.meta.frame_off = idx_off; li.meta.type = &type_i64(); li.meta.width = 8;
            VReg len = new_vreg(&type_i64());
            ThinInstr& ll = emit(ThinOp::LoadFrame, len, 0, 0, loc);
            ll.meta.frame_off = slice_off + 8; ll.meta.type = &type_i64(); ll.meta.width = 8;
            VReg cond = new_vreg(&type_bool());
            ThinInstr& c = emit(ThinOp::Cmp, cond, idx, len, loc);
            c.meta.cmp = 2;  // Lt
            c.meta.type = &type_i64(); c.meta.width = 8;
            c.meta.is_unsigned = 1;
            set_term_branch(cond, body_bb, exit_bb);
        }
        // body_bb: x = [ptr + idx*esz]; lower body
        enter_block(body_bb);
        {
            VReg ptr = new_vreg(&type_i64());
            ThinInstr& lp = emit(ThinOp::LoadFrame, ptr, 0, 0, loc);
            lp.meta.frame_off = slice_off; lp.meta.type = &type_i64(); lp.meta.width = 8;
            VReg idx = new_vreg(&type_i64());
            ThinInstr& li = emit(ThinOp::LoadFrame, idx, 0, 0, loc);
            li.meta.frame_off = idx_off; li.meta.type = &type_i64(); li.meta.width = 8;
            // element address = ptr + idx*esz
            VReg addr = new_vreg(&type_i64());
            ThinInstr& ia = emit(ThinOp::IndexAddr, addr, ptr, idx, loc);
            ia.meta.width = esz;
            ia.meta.type = elem_ty;
            ia.meta.frame_off = 0;  // base is the ptr vreg (src1)
            if (is_by_value_aggregate(elem_ty)) {
                // F76 / K3: a struct / fixed-array element is copied in full
                // (exact-width chunks) — never an 8-byte scalar move, which
                // overran a small var slot into __fe_idx and copied only
                // word 0 of a large one.
                VReg da = durable_addr(addr, loc);
                copy_addr_to_frame(da, 0, var_off, esz, loc);
            } else if (is_pair_type(elem_ty)) {
                // slice/lambda element: both words
                VReg res = new_slice_vregs(elem_ty);
                ThinInstr& ld = emit(ThinOp::LoadFrame, res, addr, 0, loc);
                ld.meta.field_off = 0; ld.meta.frame_off = 0; ld.meta.type = elem_ty; ld.meta.width = 8;
                store_scalar_local({ LoweredValue::Slice, res, 0, elem_ty }, var_off, loc);
            } else {
                // load element from [addr + 0]
                VReg res = new_vreg(elem_ty);
                ThinInstr& ld = emit(ThinOp::LoadFrame, res, 0, 0, loc);
                ld.src1 = addr; ld.meta.frame_off = 0; ld.meta.type = elem_ty; ld.meta.width = esz;
                if (elem_ty && elem_ty->is_float()) ld.meta.is_f32 = (elem_ty->prim == Prim::F32) ? 1 : 0;
                LoweredValue elem_lv{ LoweredValue::Scalar, res, 0, elem_ty };
                store_scalar_local(elem_lv, var_off, loc);
            }
            loops.push_back({latch, exit_bb, false, cleanup_scopes.size(), active_try_depth});
            lower_block(fe->body);
            loops.pop_back();
            if (cur_block().term.kind == TermKind::None) set_term_jmp(latch);
        }
        // latch: i = i + 1; budget back-edge; jmp top
        enter_block(latch);
        {
            VReg idx = new_vreg(&type_i64());
            ThinInstr& li = emit(ThinOp::LoadFrame, idx, 0, 0, loc);
            li.meta.frame_off = idx_off; li.meta.type = &type_i64(); li.meta.width = 8;
            VReg one = new_vreg(&type_i64());
            ThinInstr& o = emit(ThinOp::ConstInt, one, 0, 0, loc); o.imm.i = 1; o.meta.type = &type_i64(); o.meta.width = 8;
            VReg inc = new_vreg(&type_i64());
            ThinInstr& a = emit(ThinOp::Add, inc, idx, one, loc);
            a.meta.type = &type_i64(); a.meta.width = 8;
            ThinInstr& st = emit(ThinOp::StoreFrame, 0, inc, 0, loc);
            st.meta.frame_off = idx_off; st.meta.type = &type_i64(); st.meta.width = 8;
            emit_budget_check(cost_add(block_cost(fe->body), foreach_elem_cost(*fe)), loc);
            set_term_jmp(top);
        }
        enter_block(exit_bb);
        locals = std::move(fe_saved_locals);
        local_types = std::move(fe_saved_types);
        return;
    }
    if (auto* sw = ast_as<const SwitchStmt*>(&s)) {
        // compare chain + per-case bodies + join (mirrors tree-walker's switch lowering)
        LoweredValue subj = lower_expr(*sw->subject);
        std::vector<uint32_t> case_labels;
        for (size_t i = 0; i < sw->cases.size(); ++i) case_labels.push_back(new_block());
        uint32_t end_label = new_block();
        int default_idx = -1;
        for (size_t i = 0; i < sw->cases.size(); ++i) {
            if (sw->cases[i].is_default) { default_idx = int(i); continue; }
            if (sw->cases[i].value_hi || !sw->cases[i].alts.empty()) {
                const SwitchCase& c = sw->cases[i];
                uint32_t next_cmp = new_block();
                auto subj_now = [&]() { return subj.vreg; };
                const size_t n = 1 + c.alts.size();
                for (size_t k = 0; k < n; ++k) {
                    const Expr& lo = k == 0 ? *c.value : *c.alts[k - 1].lo;
                    const Expr* hi = k == 0 ? c.value_hi.get() : c.alts[k - 1].hi.get();
                    uint32_t nxt = (k + 1 == n) ? next_cmp : new_block();
                    emit_pat_item(subj_now, lo, hi, sw->subject->ty, case_labels[i], nxt, loc);
                    if (non_serializable) return;
                    if (k + 1 < n) enter_block(nxt);
                }
                enter_block(next_cmp);
                continue;
            }
            LoweredValue cv = lower_expr(*sw->cases[i].value);
            VReg cbool = new_vreg(&type_bool());
            ThinInstr& cb = emit(ThinOp::Cmp, cbool, subj.vreg, cv.vreg, loc);
            cb.meta.cmp = 0; cb.meta.type = sw->subject->ty; cb.meta.width = value_bytes(sw->subject->ty, ctx.structs);
            cb.meta.is_unsigned = (sw->subject->ty && sw->subject->ty->is_uint()) ? 1 : 0;
            cb.meta.is_f32 = (sw->subject->ty && sw->subject->ty->prim == Prim::F32) ? 1 : 0;  // R13
            // branch to case_labels[i] if equal, else continue to next compare in a new block
            uint32_t next_cmp = new_block();
            set_term_branch(cbool, case_labels[i], next_cmp);
            enter_block(next_cmp);
        }
        // after the chain: default or end
        set_term_jmp(default_idx >= 0 ? case_labels[size_t(default_idx)] : end_label);
        for (size_t i = 0; i < sw->cases.size(); ++i) {
            enter_block(case_labels[i]);
            loops.push_back({0, end_label, true, cleanup_scopes.size(), active_try_depth});  // break-only
            lower_block(sw->cases[i].body);
            loops.pop_back();
            if (cur_block().term.kind == TermKind::None) {
                // An EMPTY body falls into the next case (sema counts it as returning when
                // the next arm does); the last case falls out of the switch. A nonempty
                // body always ends in break/return/continue (sema), so this is unreachable.
                set_term_jmp(i + 1 < sw->cases.size() ? case_labels[i + 1] : end_label);
            }
        }
        enter_block(end_label);
        return;
    }
    if (auto* ms = ast_as<const MatchStmt*>(&s)) {
        // match (subject) { pattern => body, ... _ => default } — mirrors
        // CG::exec_stmt MatchStmt (line ~4898). Two forms:
        //   (1) literal/enum patterns on an int/bool/enum subject (the common
        //       path; valid_typed_enum_match / valid_match / valid_type_stress).
        //   (2) struct-destructure patterns on a struct subject (Tier 1;
        //       valid_struct_destructure / valid_match_guards).
        // Each arm is a separate branch (no fallthrough): compare the subject
        // against the pattern, branch to the arm body or the next arm's check;
        // the arm body runs then jumps to the end. The last arm is typically
        // the wildcard/default.
        bool has_struct_pat = false;
        for (auto& arm : ms->arms) if (arm.has_struct_pat) { has_struct_pat = true; break; }
        const bool is_payload_match = ms->subject && ms->subject->ty &&
            is_registered_struct_ty(ms->subject->ty) &&
            ctx.structs->at(ms->subject->ty->struct_name).is_payload_enum;
        if (has_struct_pat || is_payload_match) {
            // ---- struct-destructure / payload-enum match ----
            // The subject must be a local struct variable (mirrors the
            // tree-walker's requirement). Get its frame offset + type.
            int32_t subj_off = 0; const Type* subj_ty = nullptr;
            if (!local_value_offset(*ms->subject, subj_off, subj_ty)) {
                // R9 (K3-N6): a non-local subject (a global, `arr[i]`, a
                // field of an element, a call) is evaluated ONCE into an
                // Aggregate frame temp and matched there (the x86
                // tree-walker does the same, codegen.cpp MatchStmt).
                LoweredValue sv = lower_expr(*ms->subject);
                if (non_serializable) return;
                if (!agg_ok(sv)) {
                    fail("struct-destructure match subject has no struct value lowering");
                    return;
                }
                subj_off = sv.frame_off; subj_ty = sv.ty;
            }
            if (!subj_ty || !is_registered_struct_ty(subj_ty)) {
                fail("struct-destructure match subject is not a registered struct");
                return;
            }
            const StructLayout& layout = ctx.structs->at(subj_ty->struct_name);
            auto resolve_pat_field = [&](const MatchArm& arm, const std::string& fname,
                                         const Type*& out_ty, int32_t& out_off) -> bool {
                if (layout.is_payload_enum) {
                    const PayloadVariantLayout* vl = layout.find_variant(arm.struct_pat.struct_name);
                    if (!vl) return false;
                    const PayloadVariantFieldLayout* vf = vl->find_field(fname);
                    if (!vf) return false;
                    out_ty = vf->ty;
                    out_off = subj_off + layout.payload_off + vf->rel_offset;
                    return true;
                }
                auto fit = layout.fields.find(fname);
                if (fit == layout.fields.end()) return false;
                out_ty = fit->second.ty;
                out_off = subj_off + fit->second.offset;
                return true;
            };
            std::vector<uint32_t> arm_labels;
            for (size_t i = 0; i < ms->arms.size(); ++i) arm_labels.push_back(new_block());
            uint32_t end_label = new_block();
            int wildcard_idx = -1;
            // For each arm: compare tag (payload enum) + literal-matched fields + eval guard.
            for (size_t i = 0; i < ms->arms.size(); ++i) {
                if (ms->arms[i].is_wildcard) { wildcard_idx = int(i); continue; }
                if (!ms->arms[i].has_struct_pat) continue;  // mixed not supported in v1
                uint32_t arm_bb = arm_labels[i];
                uint32_t next_arm = new_block();  // fail -> next arm's check
                bool matched = true;  // tracks whether any compare was emitted
                if (layout.is_payload_enum) {
                    const PayloadVariantLayout* vl = layout.find_variant(ms->arms[i].struct_pat.struct_name);
                    if (!vl) { fail("unknown payload enum variant in match"); return; }
                    const Type* tag_ty = layout.fields.at("__tag").ty;
                    LoweredValue tv = load_scalar_local(subj_off, tag_ty, loc);
                    VReg want_tag = new_vreg(tag_ty);
                    ThinInstr& wt = emit(ThinOp::ConstInt, want_tag, 0, 0, loc);
                    wt.imm.i = vl->tag; wt.meta.type = tag_ty; wt.meta.width = layout.tag_size;
                    VReg tbool = new_vreg(&type_bool());
                    ThinInstr& tc = emit(ThinOp::Cmp, tbool, tv.vreg, want_tag, loc);
                    tc.meta.cmp = 0;  // Eq
                    tc.meta.type = tag_ty; tc.meta.width = layout.tag_size;
                    tc.meta.is_unsigned = (tag_ty && tag_ty->is_uint()) ? 1 : 0;
                    uint32_t tag_ok_bb = new_block();
                    set_term_branch(tbool, tag_ok_bb, next_arm);
                    enter_block(tag_ok_bb);
                }
                for (auto& spf : ms->arms[i].struct_pat.fields) {
                    if (!spf.literal) continue;  // capture-only, no comparison
                    const Type* ft = nullptr;
                    int32_t field_off = 0;
                    if (!resolve_pat_field(ms->arms[i], spf.name, ft, field_off)) continue;
                    // load the subject's field value
                    LoweredValue fv = load_scalar_local(field_off, ft, loc);
                    // load the literal pattern value
                    LoweredValue pv = lower_expr(*spf.literal);
                    VReg cbool = new_vreg(&type_bool());
                    ThinInstr& cb = emit(ThinOp::Cmp, cbool, fv.vreg, pv.vreg, loc);
                    cb.meta.cmp = 0;  // Eq
                    cb.meta.type = ft; cb.meta.width = value_bytes(ft, ctx.structs);
                    cb.meta.is_unsigned = (ft && ft->is_uint()) ? 1 : 0;
                    cb.meta.is_f32 = (ft && ft->prim == Prim::F32) ? 1 : 0;  // R13 (F177)
                    // mismatch -> next arm; match -> continue to next field/guard
                    uint32_t cont_bb = new_block();
                    set_term_branch(cbool, cont_bb, next_arm);
                    enter_block(cont_bb);
                    matched = true;
                }
                // Guard check (if present): eval the guard, fail if false.
                if (ms->arms[i].guard) {
                    // Bind the arm's capture fields as locals BEFORE the guard
                    // (the guard references them). The captures are the
                    // non-literal fields.
                    auto saved_locals = locals;
                    auto saved_types = local_types;
                    for (auto& spf : ms->arms[i].struct_pat.fields) {
                        if (spf.literal) continue;  // capture-only
                        const Type* ft = nullptr;
                        int32_t field_off = 0;
                        if (!resolve_pat_field(ms->arms[i], spf.name, ft, field_off)) continue;
                        bind_struct_capture(spf.name, ft, field_off, loc);
                    }
                    LoweredValue gv = lower_expr(*ms->arms[i].guard);
                    VReg zero = new_vreg(gv.ty ? gv.ty : &type_bool());
                    ThinInstr& z = emit(ThinOp::ConstInt, zero, 0, 0, loc);
                    z.imm.i = 0; z.meta.type = gv.ty ? gv.ty : &type_bool();
                    z.meta.width = value_bytes(gv.ty ? gv.ty : &type_bool(), ctx.structs);
                    VReg gbool = new_vreg(&type_bool());
                    ThinInstr& cb = emit(ThinOp::Cmp, gbool, gv.vreg, zero, loc);
                    cb.meta.cmp = 0; cb.meta.type = gv.ty ? gv.ty : &type_bool();
                    cb.meta.width = value_bytes(gv.ty ? gv.ty : &type_bool(), ctx.structs);
                    cb.meta.is_unsigned = (gv.ty && gv.ty->is_uint()) ? 1 : 0;
                    // guard==0 -> next arm; else arm body
                    set_term_branch(gbool, next_arm, arm_bb);
                    // restore scope (captures were only for the guard eval)
                    locals = std::move(saved_locals);
                    local_types = std::move(saved_types);
                    (void)matched;
                } else {
                    // no guard: all literal fields matched -> arm body
                    if (cur_block().term.kind == TermKind::None) set_term_jmp(arm_bb);
                }
                enter_block(next_arm);
            }
            // after the chain: wildcard (its guard honoured, RC32) or end
            emit_match_default(*ms, wildcard_idx, arm_labels, end_label, loc);
            if (non_serializable) return;
            // Arm bodies: bind captures (for arms WITHOUT a guard, the captures
            // are bound here; for arms WITH a guard, the guard already bound
            // them in its own scope, so rebind here for the body).
            for (size_t i = 0; i < ms->arms.size(); ++i) {
                enter_block(arm_labels[i]);
                auto saved_locals = locals;
                auto saved_types = local_types;
                if (ms->arms[i].has_struct_pat) {
                    for (auto& spf : ms->arms[i].struct_pat.fields) {
                        if (spf.literal) continue;  // capture-only
                        const Type* ft = nullptr;
                        int32_t field_off = 0;
                        if (!resolve_pat_field(ms->arms[i], spf.name, ft, field_off)) continue;
                        bind_struct_capture(spf.name, ft, field_off, loc);
                    }
                }
                loops.push_back({0, end_label, true, cleanup_scopes.size(), active_try_depth});  // break-only
                lower_block(ms->arms[i].body);
                loops.pop_back();
                locals = std::move(saved_locals);
                local_types = std::move(saved_types);
                if (cur_block().term.kind == TermKind::None) set_term_jmp(end_label);
            }
            enter_block(end_label);
            return;
        }
        // ---- literal/enum pattern match ----
        // eval the subject -> a Scalar; store to a subject frame slot (the IR
        // holds the subject across the compare chain in a frame slot, unlike
        // the tree-walker which holds it in a volatile register).
        LoweredValue subj = lower_expr(*ms->subject);
        int32_t subj_off = alloc_temp(
                                       ms->subject->ty ? ms->subject->ty : &type_i64());
        store_scalar_local(subj, subj_off, loc);
        std::vector<uint32_t> arm_labels;
        for (size_t i = 0; i < ms->arms.size(); ++i) arm_labels.push_back(new_block());
        uint32_t end_label = new_block();
        int wildcard_idx = -1;
        for (size_t i = 0; i < ms->arms.size(); ++i) {
            if (ms->arms[i].is_wildcard) { wildcard_idx = int(i); continue; }
            if (ms->arms[i].pattern_hi || !ms->arms[i].alts.empty()) {
                // several values / ranges: test each item, any hit goes to the guard (if any) / the body
                const MatchArm& arm = ms->arms[i];
                uint32_t next_cmp = new_block();
                uint32_t target = arm.guard ? new_block() : arm_labels[i];
                auto subj_now = [&]() { return load_scalar_local(subj_off, ms->subject->ty, loc).vreg; };
                const size_t n = 1 + arm.alts.size();
                for (size_t k = 0; k < n; ++k) {
                    const Expr& lo = k == 0 ? *arm.pattern : *arm.alts[k - 1].lo;
                    const Expr* hi = k == 0 ? arm.pattern_hi.get() : arm.alts[k - 1].hi.get();
                    uint32_t nxt = (k + 1 == n) ? next_cmp : new_block();
                    emit_pat_item(subj_now, lo, hi, ms->subject->ty, target, nxt, loc);
                    if (non_serializable) return;
                    if (k + 1 < n) enter_block(nxt);
                }
                if (arm.guard) {
                    enter_block(target);
                    emit_guard_branch(*arm.guard, arm_labels[i], next_cmp, loc);
                    if (non_serializable) return;
                }
                enter_block(next_cmp);
                continue;
            }
            // reload subject + load pattern, compare Eq
            LoweredValue sv = load_scalar_local(subj_off, ms->subject->ty, loc);
            LoweredValue pv = lower_expr(*ms->arms[i].pattern);
            VReg cbool = new_vreg(&type_bool());
            ThinInstr& cb = emit(ThinOp::Cmp, cbool, sv.vreg, pv.vreg, loc);
            cb.meta.cmp = 0;  // Eq
            cb.meta.type = ms->subject->ty; cb.meta.width = value_bytes(ms->subject->ty, ctx.structs);
            cb.meta.is_unsigned = (ms->subject->ty && ms->subject->ty->is_uint()) ? 1 : 0;
            cb.meta.is_f32 = (ms->subject->ty && ms->subject->ty->prim == Prim::F32) ? 1 : 0;  // R13
            // equal -> arm body (or its guard); else next arm's check in a new block
            uint32_t next_cmp = new_block();
            if (ms->arms[i].guard) {
                // RC32: a guard on a literal arm is evaluated only after the
                // pattern matched; a false guard falls through to the next
                // arm's check (source order), exactly like a struct arm.
                uint32_t guard_bb = new_block();
                set_term_branch(cbool, guard_bb, next_cmp);
                enter_block(guard_bb);
                emit_guard_branch(*ms->arms[i].guard, arm_labels[i], next_cmp, loc);
                if (non_serializable) return;
            } else {
                set_term_branch(cbool, arm_labels[i], next_cmp);
            }
            enter_block(next_cmp);
        }
        // after the chain: wildcard arm (its guard honoured, RC32) or end
        emit_match_default(*ms, wildcard_idx, arm_labels, end_label, loc);
        if (non_serializable) return;
        for (size_t i = 0; i < ms->arms.size(); ++i) {
            enter_block(arm_labels[i]);
            loops.push_back({0, end_label, true, cleanup_scopes.size(), active_try_depth});  // break-only
            lower_block(ms->arms[i].body);
            loops.pop_back();
            if (cur_block().term.kind == TermKind::None) set_term_jmp(end_label);
        }
        enter_block(end_label);
        return;
    }
    // Tier 4: try { ... } catch (name) { ... } — lowered to the CFG as a
    // TryCatch (inline setjmp into context_t::catch_bufs, catch_target = the
    // catch block) in the try block, the try body in following blocks, a
    // CatchCleanup(imm=1) (normal-completion pop) + Jmp end at the try body's
    // tail, a catch block (CatchEntry loads thrown_value into the catch_name
    // slot + the catch body + Jmp end), and a continuation end block. A throw
    // is the Throw op (longjmp-or-trap). Mirrors CG::exec_stmt's TryCatchStmt /
    // ThrowStmt; the emit (thin_emit.cpp) reuses the same X64Emitter sequence +
    // context_offsets + emit_trap, so the IR-backend try/catch is byte-for-byte
    // the same setjmp/longjmp as the tree-walker's.
    if (auto* tc = ast_as<const TryCatchStmt*>(&s)) {
        if (!ctx.use_context_reg) {
            // Without a context register the catch stack is unavailable. Fall
            // back to the tree-walker (which emits the loud trap), not a silent
            // miscompile. (The Red 9 gate compiles try/catch with
            // use_context_reg=true, so this path is the host-setup-error guard.)
            non_serializable = true;
            non_serializable_reason =
                "try/catch requires a context register (use_context_reg); "
                "falling back to tree-walker";
            return;
        }
        bool any_filtered = false;
        bool has_catch_all = false;
        bool any_payload_catch = false;
        for (const auto& cc : tc->catches) {
            if (!cc.type) has_catch_all = true;
            else {
                any_filtered = true;
                if (is_payload_enum_ty(cc.type.get())) any_payload_catch = true;
            }
        }
        const bool need_payload_slot = any_payload_catch || (any_filtered && !has_catch_all);
        uint32_t catch_bb = new_block();   // pre-allocate the catch target
        uint32_t end_bb   = new_block();   // pre-allocate the continuation
        // Bind the catch value i64 slot up front (the CatchEntry op loads
        // thrown_value here). Reserved under a hidden temp name so a same-named
        // outer variable stays untouched in the try body and after the statement.
        int32_t catch_off = alloc_temp(&type_i64());
        int32_t tag_off = any_filtered ? alloc_temp(&type_i64()) : 0;
        int32_t payload_off = need_payload_slot
            ? alloc_raw_bytes(8 + context_t::MAX_THROWN_PAYLOAD_BYTES) : 0;
        // TryCatch: inline setjmp. meta.slot = catch block id; meta.frame_off =
        // the catch value slot (carried for the CatchEntry op's reference).
        ThinInstr& tcop = emit(ThinOp::TryCatch, 0, 0, 0, loc);
        tcop.meta.slot = int32_t(catch_bb);
        tcop.meta.frame_off = catch_off;
        tcop.meta.type = &type_i64(); tcop.meta.width = 8;
        ++active_try_depth;
        handler_marks.push_back(cleanup_scopes.size());
        lower_block(tc->try_body);
        handler_marks.pop_back();
        --active_try_depth;
        // Normal try completion: pop the catch handler + jump to end. If the
        // try body already terminated (a return/throw/break), the block is
        // sealed and this is unreachable — only emit when the block is open.
        if (cur_block().term.kind == TermKind::None) {
            ThinInstr& pop = emit(ThinOp::CatchCleanup, 0, 0, 0, loc);
            pop.imm.i = 1; pop.meta.type = &type_i64(); pop.meta.width = 8;
            set_term_jmp(end_bb);
        }
        // Catch block: a throw's longjmp restored registers + rsp + rip to
        // land at block_labels[catch_bb]. Load thrown_value into catch_off
        // (and thrown_type_id into tag_off if any clause is filtered).
        enter_block(catch_bb);
        ThinInstr& centry = emit(ThinOp::CatchEntry, 0, 0, 0, loc);
        centry.meta.frame_off = catch_off;
        centry.meta.field_off = tag_off;
        centry.meta.data_temp_off = payload_off;
        centry.meta.type = &type_i64(); centry.meta.width = 8;
        if (tc->catches.size() == 1 && !tc->catches[0].type) {
            const auto& cc = tc->catches[0];
            auto saved_locals = locals;
            auto saved_types = local_types;
            locals.set(cc.name, catch_off);
            local_types.set(cc.name, &type_i64());
            lower_block(cc.body);
            locals = std::move(saved_locals);
            local_types = std::move(saved_types);
            if (cur_block().term.kind == TermKind::None) set_term_jmp(end_bb);
        } else {
            bool emitted_catch_all = false;
            for (const auto& cc : tc->catches) {
                if (!cc.type) {
                    auto saved_locals = locals;
                    auto saved_types = local_types;
                    locals.set(cc.name, catch_off);
                    local_types.set(cc.name, &type_i64());
                    lower_block(cc.body);
                    locals = std::move(saved_locals);
                    local_types = std::move(saved_types);
                    if (cur_block().term.kind == TermKind::None) set_term_jmp(end_bb);
                    emitted_catch_all = true;
                    break;
                }
                const Type* et = cc.type.get();
                const bool is_payload = is_payload_enum_ty(et);
                const std::string& en = is_payload ? et->struct_name : et->enum_name;
                const int64_t want_tag = enum_error_tag(en);
                int32_t want_len = 0;
                if (is_payload) {
                    const StructLayout& layout = ctx.structs->at(et->struct_name);
                    if (layout.size < 0 || layout.size > context_t::MAX_THROWN_PAYLOAD_BYTES) {
                        fail("payload enum '" + en + "' exceeds maximum thrown payload size");
                        return;
                    }
                    want_len = layout.size;
                }
                uint32_t body_bb = new_block();
                uint32_t next_bb = new_block();
                VReg tag_v = new_vreg(&type_i64());
                {
                    ThinInstr& lt = emit(ThinOp::LoadFrame, tag_v, 0, 0, loc);
                    lt.meta.frame_off = tag_off; lt.meta.type = &type_i64(); lt.meta.width = 8;
                }
                VReg want_v = new_vreg(&type_i64());
                {
                    ThinInstr& wc = emit(ThinOp::ConstInt, want_v, 0, 0, loc);
                    wc.imm.i = want_tag; wc.meta.type = &type_i64(); wc.meta.width = 8;
                }
                VReg cond = new_vreg(&type_bool());
                {
                    ThinInstr& cmp = emit(ThinOp::Cmp, cond, tag_v, want_v, loc);
                    cmp.meta.cmp = 0; /* Eq */ cmp.meta.type = &type_i64(); cmp.meta.width = 8;
                }
                if (payload_off != 0) {
                    uint32_t len_check_bb = new_block();
                    set_term_branch(cond, len_check_bb, next_bb);
                    enter_block(len_check_bb);
                    VReg plen_v = new_vreg(&type_i64());
                    {
                        ThinInstr& lp = emit(ThinOp::LoadFrame, plen_v, 0, 0, loc);
                        lp.meta.frame_off = payload_off; lp.meta.type = &type_i64(); lp.meta.width = 8;
                    }
                    VReg wlen_v = new_vreg(&type_i64());
                    {
                        ThinInstr& wl = emit(ThinOp::ConstInt, wlen_v, 0, 0, loc);
                        wl.imm.i = want_len; wl.meta.type = &type_i64(); wl.meta.width = 8;
                    }
                    VReg lcond = new_vreg(&type_bool());
                    {
                        ThinInstr& lcmp = emit(ThinOp::Cmp, lcond, plen_v, wlen_v, loc);
                        lcmp.meta.cmp = 0; /* Eq */ lcmp.meta.type = &type_i64(); lcmp.meta.width = 8;
                    }
                    set_term_branch(lcond, body_bb, next_bb);
                } else {
                    set_term_branch(cond, body_bb, next_bb);
                }
                enter_block(body_bb);
                int32_t var_off = alloc_temp(et);
                if (is_payload) {
                    copy_frame_frame(var_off, payload_off + 8, want_len, loc);
                } else {
                    VReg val_v = new_vreg(&type_i64());
                    ThinInstr& lv = emit(ThinOp::LoadFrame, val_v, 0, 0, loc);
                    lv.meta.frame_off = catch_off; lv.meta.type = &type_i64(); lv.meta.width = 8;
                    ThinInstr& sv = emit(ThinOp::StoreFrame, 0, val_v, 0, loc);
                    sv.meta.frame_off = var_off; sv.meta.type = et;
                    sv.meta.width = value_bytes(et, ctx.structs);
                }
                {
                    auto saved_locals = locals;
                    auto saved_types = local_types;
                    locals.set(cc.name, var_off);
                    local_types.set(cc.name, et);
                    lower_block(cc.body);
                    locals = std::move(saved_locals);
                    local_types = std::move(saved_types);
                }
                if (cur_block().term.kind == TermKind::None) set_term_jmp(end_bb);
                enter_block(next_bb);
            }
            if (!emitted_catch_all) {
                // No clause matched: run enclosing defers, then re-throw with
                // the original (value, tag, payload).
                const size_t mark = handler_marks.empty() ? 0 : handler_marks.back();
                if (scopes_have_sites_from(mark)) emit_cleanups_to(mark, loc);
                VReg val_v = new_vreg(&type_i64());
                {
                    ThinInstr& lv = emit(ThinOp::LoadFrame, val_v, 0, 0, loc);
                    lv.meta.frame_off = catch_off; lv.meta.type = &type_i64(); lv.meta.width = 8;
                }
                VReg tag_v = new_vreg(&type_i64());
                {
                    ThinInstr& lt = emit(ThinOp::LoadFrame, tag_v, 0, 0, loc);
                    lt.meta.frame_off = tag_off; lt.meta.type = &type_i64(); lt.meta.width = 8;
                }
                ThinInstr& rth = emit(ThinOp::Throw, 0, val_v, tag_v, loc);
                rth.meta.frame_off = payload_off; rth.meta.len = 0;
                rth.meta.type = &type_i64(); rth.meta.width = 8;
                set_term_trap(uint8_t(TrapReason::None));
            }
        }
        // Continuation end block.
        enter_block(end_bb);
        return;
    }
    // Tier 4: throw expr; — the Throw op. Eval the i64 value into a vreg, then
    // Throw(src1 = that vreg). Emit stores it into context_t::thrown_value +
    // longjmps to the nearest catch (or traps UnhandledThrow). Mirrors CG's
    // ThrowStmt.
    if (auto* th = ast_as<const ThrowStmt*>(&s)) {
        if (th->assert_trap) {   // GA-LANG-08: a failed assert: a Trap terminator with its own reason, place and text
            set_term_trap(uint8_t(TrapReason::AssertFailed), th->loc, intern_trap_text(th->assert_detail));
            new_and_enter();
            return;
        }
        if (!ctx.use_context_reg) {
            non_serializable = true;
            non_serializable_reason =
                "throw requires a context register (use_context_reg); "
                "falling back to tree-walker";
            return;
        }
        // GA-LANG-13 Slice 2: throwing a POD payload enum by value.
        if (th->value && th->value->ty && is_payload_enum_ty(th->value->ty)) {
            const Type* vt = th->value->ty;
            const StructLayout& layout = ctx.structs->at(vt->struct_name);
            if (layout.size < 0 || layout.size > context_t::MAX_THROWN_PAYLOAD_BYTES) {
                fail("payload enum '" + vt->struct_name + "' exceeds maximum thrown payload size");
                return;
            }
            int32_t src_off = 0; const Type* src_ty = nullptr;
            if (!local_value_offset(*th->value, src_off, src_ty)) {
                LoweredValue sv = lower_expr(*th->value);
                if (non_serializable) return;
                if (!agg_ok(sv)) {
                    fail("thrown payload enum expression has no aggregate lowering");
                    return;
                }
                src_off = sv.frame_off;
            }
            // Expose the variant discriminant as thrown_value (matches scalar typed enums).
            const Type* tag_ty = layout.fields.at("__tag").ty;
            LoweredValue tv = load_scalar_local(src_off, tag_ty, loc);
            VReg val = tv.vreg;
            if (tag_ty && tag_ty->prim != Prim::I64) {
                VReg ext = new_vreg(&type_i64());
                ThinInstr& cv = emit(ThinOp::Cast, ext, val, 0, loc);
                cv.meta.type = &type_i64(); cv.meta.width = 8;
                cv.meta.is_unsigned = tag_ty->is_uint() ? 1 : 0;
                val = ext;
            }
            int64_t err_tag = enum_error_tag(vt->struct_name);
            int32_t th_off = src_off;
            int32_t th_len = layout.size;
            const size_t mark = handler_marks.empty() ? 0 : handler_marks.back();
            if (scopes_have_sites_from(mark)) {
                int32_t snap = unwind_payload_slot();
                VReg len_v = new_vreg(&type_i64());
                ThinInstr& lc = emit(ThinOp::ConstInt, len_v, 0, 0, loc);
                lc.imm.i = layout.size; lc.meta.type = &type_i64(); lc.meta.width = 8;
                ThinInstr& sl = emit(ThinOp::StoreFrame, 0, len_v, 0, loc);
                sl.meta.frame_off = snap; sl.meta.type = &type_i64(); sl.meta.width = 8;
                copy_frame_frame(snap + 8, src_off, layout.size, loc);
                emit_unwind_frame(ThinOp::StoreFrame, 0, val, loc);
                emit_cleanups_to(mark, loc);
                val = new_vreg(&type_i64());
                emit_unwind_frame(ThinOp::LoadFrame, val, 0, loc);
                th_off = snap;
                th_len = 0; // dynamic snapshot
            }
            VReg tag_v = new_vreg(&type_i64());
            ThinInstr& tc_i = emit(ThinOp::ConstInt, tag_v, 0, 0, loc);
            tc_i.imm.i = err_tag; tc_i.meta.type = &type_i64(); tc_i.meta.width = 8;
            ThinInstr& top = emit(ThinOp::Throw, 0, val, tag_v, loc);
            top.meta.frame_off = th_off;
            top.meta.len = th_len;
            top.meta.type = &type_i64(); top.meta.width = 8;
            set_term_trap(uint8_t(TrapReason::None));
            new_and_enter();
            return;
        }
        LoweredValue v = th->value ? lower_expr(*th->value) : LoweredValue{LoweredValue::Scalar, 0, 0, &type_i64()};
        VReg val = v.vreg;
        if (val == 0) {
            // void throw (`throw;`): throw 0.
            val = new_vreg(&type_i64());
            ThinInstr& z = emit(ThinOp::ConstInt, val, 0, 0, loc);
            z.imm.i = 0; z.meta.type = &type_i64(); z.meta.width = 8;
        }
        // GA-LANG-15: tag 0 for plain integers, non-zero hash for typed enums.
        int64_t err_tag = 0;
        if (th->value && th->value->ty && !th->value->ty->enum_name.empty())
            err_tag = enum_error_tag(th->value->ty->enum_name);
        // GA-LANG-01: run the pending defers of every scope between here and the
        // innermost in-function handler before leaving. The value is parked in
        // a frame slot across the cleanup blocks (vregs are not durable there).
        {
            const size_t mark = handler_marks.empty() ? 0 : handler_marks.back();
            if (scopes_have_sites_from(mark)) {
                emit_unwind_frame(ThinOp::StoreFrame, 0, val, loc);
                emit_cleanups_to(mark, loc);
                val = new_vreg(&type_i64());
                emit_unwind_frame(ThinOp::LoadFrame, val, 0, loc);
            }
        }
        VReg tag_v = 0;
        if (err_tag != 0) {
            tag_v = new_vreg(&type_i64());
            ThinInstr& tc_i = emit(ThinOp::ConstInt, tag_v, 0, 0, loc);
            tc_i.imm.i = err_tag; tc_i.meta.type = &type_i64(); tc_i.meta.width = 8;
        }
        ThinInstr& top = emit(ThinOp::Throw, 0, val, tag_v, loc);
        top.meta.type = &type_i64(); top.meta.width = 8;
        // A throw never falls through. Seal this block with a Trap terminator
        // (unreachable: the emit either longjmps or traps) + start a fresh
        // unreachable block so subsequent lowering has somewhere to go.
        set_term_trap(uint8_t(TrapReason::None));
        new_and_enter();
        return;
    }
    if (auto* bs = ast_as<const BlockStmt*>(&s)) {
        if (bs->tc_scope && share_slots) { open_tc_scope(); lower_block(bs->block); close_tc_scope(); }
        else lower_block(bs->block);
        return;
    }
    if (ast_as<const BreakStmt*>(&s)) {
        if (!loops.empty()) {
            emit_cleanups_to(loops.back().cleanup_depth, loc);
            emit_catch_unwind(loops.back().try_depth, loc);
            set_term_jmp(loops.back().exit_bb);
            // start a fresh (unreachable) block so subsequent lowering has somewhere to go
            new_and_enter();
        }
        return;
    }
    if (ast_as<const ContinueStmt*>(&s)) {
        // skip past enclosing switch frames; continue targets the nearest real loop
        for (int i = int(loops.size()) - 1; i >= 0; --i) {
            if (!loops[size_t(i)].is_switch) {
                emit_cleanups_to(loops[size_t(i)].cleanup_depth, loc);
                emit_catch_unwind(loops[size_t(i)].try_depth, loc);
                set_term_jmp(loops[size_t(i)].cond_bb);
                new_and_enter();
                break;
            }
        }
        return;
    }
    // Defensive: any statement type not handled above (a future node, or a
    // ForEachStmt/MatchStmt arm with an unsupported sub-feature) must NOT
    // silently lower to nothing. Flag non_serializable so the function falls
    // back to the tree-walker (the post-lowering check honors it).
    non_serializable = true;
    non_serializable_reason =
        "unhandled statement node reached IR lowering; falling back to tree-walker";
}

} // namespace

ThinFunction lower_function(const FuncDecl& f, const CodeGenCtx& ctx) {
    {
        ThinLowerer lw(ctx, f);
        ThinFunction r = lw.run();
        if (!lw.share_violation) return r;
        g_thin_lower_retried_fns.fetch_add(1, std::memory_order_relaxed);
    }
    ThinLowerer lw(ctx, f, /*allow_share=*/false);   // the sharing check refused the layout: every temporary keeps its own bytes
    return lw.run();
}

} // namespace ember

namespace ember {

// longest chain by DFS with colours; any back edge means recursion
static int32_t longest_call_chain(const std::vector<std::vector<uint32_t>>& edges, const std::vector<uint8_t>& has_native) {
    const size_t n = edges.size();
    std::vector<int32_t> depth(n, -1);
    std::vector<uint8_t> col(n, 0);
    // an explicit stack: a chain of many thousands of functions must not use the thread's stack (a host may give 1 MB)
    struct Frame { uint32_t u; size_t next; int32_t d; };
    std::vector<Frame> stk;
    auto go = [&](uint32_t root) -> bool {
        col[root] = 1;
        stk.push_back({root, 0, has_native[root] ? 1 : 0});
        while (!stk.empty()) {
            Frame& f = stk.back();
            if (f.next < edges[f.u].size()) {
                const uint32_t v = edges[f.u][f.next];
                if (col[v] == 1) return false;
                if (col[v] == 0) { col[v] = 1; const int32_t dv = has_native[v] ? 1 : 0; stk.push_back({v, 0, dv}); continue; }   // (f may be invalid after the push: nothing of it is used)
                f.d = std::max(f.d, depth[v] + 1);
                ++f.next;
                continue;
            }
            col[f.u] = 2; depth[f.u] = f.d;
            const uint32_t done = f.u;
            stk.pop_back();
            if (!stk.empty()) { Frame& p = stk.back(); p.d = std::max(p.d, depth[done] + 1); ++p.next; }
        }
        return true;
    };
    int32_t worst = 0;
    for (uint32_t i = 0; i < n; ++i) { if (col[i] == 0 && !go(i)) return -1; worst = std::max(worst, depth[i]); }
    return worst;
}

int32_t thin_call_graph_depth(const std::vector<const ThinFunction*>& fns,
                              const std::function<std::vector<uint32_t>(const ThinInstr&)>& indirect) {
    const size_t n = fns.size();
    std::unordered_map<int32_t, uint32_t> slot_to_fn;
    for (uint32_t i = 0; i < n; ++i) slot_to_fn[fns[i]->slot] = i;
    std::vector<std::vector<uint32_t>> edges(n);
    std::vector<uint8_t> has_native(n, 0);
    for (size_t i = 0; i < n; ++i) {
        for (const auto& b : fns[i]->blocks) for (const auto& in : b.instrs) {
            if (in.op == ThinOp::CallScript) {
                auto it = slot_to_fn.find(in.meta.slot);
                if (it == slot_to_fn.end()) return -1;
                edges[i].push_back(it->second);
            } else if (in.op == ThinOp::CallNative) has_native[i] = 1;
            else if (in.op == ThinOp::CallIndirect && indirect) {   // every function the handle may reach
                for (uint32_t c : indirect(in)) edges[i].push_back(c);
            }
            else if (in.op == ThinOp::CallIndirect || in.op == ThinOp::CallCrossModule) return -1;
        }
    }
    return longest_call_chain(edges, has_native);
}

ThinCallFacts thin_call_facts(const ThinFunction& f) {
    ThinCallFacts r;
    for (const auto& b : f.blocks)
        for (const auto& in : b.instrs) switch (in.op) {
            case ThinOp::CallScript: r.callees.push_back(in.meta.slot); break;
            case ThinOp::CallNative: r.calls_native = true; if (!in.native_fn) r.null_native = true; break;
            case ThinOp::CallIndirect: case ThinOp::CallCrossModule: r.calls_unseen = true; break;
            default: break;
        }
    std::sort(r.callees.begin(), r.callees.end());
    r.callees.erase(std::unique(r.callees.begin(), r.callees.end()), r.callees.end());
    return r;
}

int32_t thin_call_graph_depth(const std::vector<int32_t>& slots, const std::vector<ThinCallFacts>& facts) {
    std::unordered_map<int32_t, uint32_t> slot_to_fn;
    for (uint32_t i = 0; i < slots.size(); ++i) slot_to_fn[slots[i]] = i;
    std::vector<std::vector<uint32_t>> edges(slots.size());
    std::vector<uint8_t> has_native(slots.size(), 0);
    for (size_t i = 0; i < slots.size(); ++i) {
        if (facts[i].calls_unseen) return -1;
        for (int32_t c : facts[i].callees) {
            const auto it = slot_to_fn.find(c);
            if (it == slot_to_fn.end()) return -1;
            edges[i].push_back(it->second);
        }
        has_native[i] = facts[i].calls_native;
    }
    return longest_call_chain(edges, has_native);
}

}  // namespace ember
