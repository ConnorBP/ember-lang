// ember AST + Type. Node shapes per docs/spec/COMPILER_PIPELINE.md Section 3.
#pragma once
#include "lexer.hpp"
#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include <variant>
#include <optional>
#include <unordered_map>

namespace ember {

// --- types ---
enum class Prim : uint8_t {
    Void, Bool,
    I8, I16, I32, I64,
    U8, U16, U32, U64,
    F32, F64,
};

struct Type {
    // a value type: primitive, named struct, fixed-array-of, or slice-of
    Prim prim = Prim::Void;
    std::string struct_name;        // non-empty iff this is a named struct type
    bool is_slice = false;          // T[]
    uint32_t array_len = 0;        // 0 = not a fixed array; >0 = T[N]
    std::shared_ptr<Type> elem;     // element type for slice/array
    // Tier 1 typed enums (docs/planning/plan_ENUMS.md §6): a typed enum
    // `enum Color : i32 { ... }` makes `Color` a REAL type. It is represented
    // representationally as its backing integer (prim = backing prim,
    // struct_name empty — so codegen/byte_size/align treat it as the backing
    // int and ALL existing int code paths work unchanged), tagged with
    // enum_name = "Color" so Type::same() distinguishes it from a plain int
    // (int->enum assignment is rejected) and from every other typed enum.
    // is_int()/is_uint() return true for a typed enum (it IS an integer
    // value); sema's is_plain_integer() excludes typed enums (enum_name set)
    // so the int<->int widening matrix does not silently accept int->enum.
    std::string enum_name;          // non-empty iff this is a typed-enum type

    // v1.0 Tier 2 first-class function refs (docs/planning/plan_FUNCTION_REFS.md §2): a
    // function handle is Prim::I64 with is_fn_handle=true. Representation is
    // identical to a plain i64 (8 bytes, GP reg, Win64 i64 ABI); the tag is
    // metadata for the call-target guard (§5) + diagnostics. recorded_* carry
    // the source fn's signature when known (a `&fib`-typed local); a bare `fn`
    // parameter has has_recorded_sig=false (accepts any fn, args unchecked at
    // the type level — the runtime guard still validates the handle, §7).
    bool is_fn_handle = false;
    bool has_recorded_sig = false;
    std::vector<std::shared_ptr<Type>> recorded_params;  // empty unless is_fn_handle
    std::shared_ptr<Type> recorded_ret;                  // null unless is_fn_handle
    // v1.0 Tier 2 cross-module handles (`&mod::fn`): a cross-module handle is
    // a fn handle tagged is_cross_module_handle=true. Type::same() treats a
    // cross-module handle and an intra-module handle (with matching recorded
    // sigs) as DISTINCT — the two handle spaces do not intermix at the type
    // level (a `let h: fn(i64)->i64 = &lib::double;` is a sema error). A BARE
    // `fn` (has_recorded_sig=false) accepts either kind — the "any fn" escape
    // hatch — so a cross-module handle can still be passed to a `fn`-typed
    // parameter and called (the runtime guard routes on bit 63, not the type).
    bool is_cross_module_handle = false;
    // Lambdas with by-value capture (#20): a lambda value is a 16-byte pair
    // {fn_slot:i64, env_ptr:i64} — the same two-word ABI as a slice {ptr,len}.
    // recorded_params/recorded_ret carry the lambda's DECLARED signature
    // (the user-visible params, NOT the hidden env param); has_recorded_sig is
    // always true for a lambda type. is_lambda makes the type 16 bytes
    // (byte_size/align/words_for_type treat it like a slice) so the existing
    // slice store/load/call-arg machinery handles the pair with zero new
    // storage code. A lambda-typed local is called via a dedicated call path
    // (sema sets is_lambda_call) that passes env_ptr as the hidden first arg.
    bool is_lambda = false;
    // Tier 3 Tracing GC heap reference (`*T`): an 8-byte managed pointer to a
    // GcHeap-allocated object of type `elem` (prim = Prim::I64 so GP register
    // ABI & load/store width match 8-byte integers; sema excludes it from
    // numeric integer operations and registers its frame/global slots in
    // GcFrameMap / GcGlobalRoots). `elem == nullptr` represents an untyped
    // `null` literal before adopting a concrete `*T`.
    bool is_gc_ref = false;
    // Sema-internal: the type of an expression that already failed (its error was
    // reported). Compatible with everything so no second error follows from it.
    bool is_error = false;
    // GA-LANG-14 phase 2: a PARAMETER `l: T[..]` is a reference to the caller's list place. Its internal type is the one-element
    // slice `Core[]` of the list's core struct, with this mark; to_string() spells it `T[..]`.
    bool list_ref = false;

    bool is_int() const;            // any i*/u*
    bool is_uint() const;          // any u*
    // D2 (--debug): a PLAIN signed i8/i16/i32/i64 (not unsigned, bool, typed enum,
    // fn handle, gc ref, slice, lambda, aggregate): the only types whose
    // + - * neg ++ -- += -= *= are overflow-checked.
    bool is_checked_signed() const;
    bool is_float() const;          // f32/f64
    bool is_bool() const;
    bool is_void() const { return prim == Prim::Void && struct_name.empty() && !is_slice && !is_gc_ref && !is_lambda && array_len==0; }
    bool is_struct() const { return !struct_name.empty(); }
    size_t byte_size() const;       // for sizeof / frame layout
    uint32_t align() const;
    bool same(const Type& o) const; // nominal equality
    std::string to_string() const;
};

// (inline: the lowering and the emitters ask these for every instruction)
inline bool Type::is_int() const {
    switch (prim) {
    case Prim::I8:case Prim::I16:case Prim::I32:case Prim::I64:
    case Prim::U8:case Prim::U16:case Prim::U32:case Prim::U64:
        return struct_name.empty() && !is_slice && !is_lambda && array_len==0;
    default: return false;
    }
}
inline bool Type::is_checked_signed() const {
    switch (prim) {
    case Prim::I8:case Prim::I16:case Prim::I32:case Prim::I64:
        return struct_name.empty() && !is_slice && !is_lambda && array_len==0 &&
               !is_fn_handle && !is_gc_ref;   // a typed enum with a signed backing is checked too (D2)
    default: return false;
    }
}
inline bool Type::is_uint() const {
    switch (prim) {
    case Prim::U8:case Prim::U16:case Prim::U32:case Prim::U64:
        return struct_name.empty() && !is_slice && !is_gc_ref && array_len==0;
    default: return false;
    }
}
inline bool Type::is_float() const {
    return (prim==Prim::F32 || prim==Prim::F64) && struct_name.empty() && !is_slice && !is_lambda && !is_gc_ref && array_len==0;
}
inline bool Type::is_bool() const {
    return prim==Prim::Bool && struct_name.empty() && !is_slice && !is_lambda && !is_gc_ref && array_len==0;
}

// common: shared primitive type singletons
const Type& type_void();
const Type& type_bool();
const Type& type_i64();
const Type& type_u64();
const Type& type_f32();
const Type& type_f64();
Type make_slice(std::shared_ptr<Type> elem);
Type make_array(std::shared_ptr<Type> elem, uint32_t n);
Type make_gc_ref(std::shared_ptr<Type> elem);
Type make_struct(std::string name);
Type make_prim(Prim p);

// --- source location on every node ---
struct Loc { uint32_t line; uint32_t col; };

// --- AST nodes ---
struct Node {
    Loc loc;
    virtual ~Node() = default;
};
using NodePtr = std::unique_ptr<Node>;

// expressions
struct Expr;
using ExprPtr = std::unique_ptr<Expr>;
namespace ast_detail { class DeadList; }
struct Expr : Node {
    union {
        const Type* ty = nullptr;  // ty filled by sema
        Expr* next_dead;           // while a tree is taken down (ast_detail::teardown), and only then
    };
    // Moves every directly-owned child expression into `out`, leaving this
    // node's child slots null. Overridden by every node that owns child
    // expressions; used by ast_detail::teardown (below) so destroying an
    // arbitrarily long chain (`1+1+...+1`, `x as T as T ...`, `a[0][0]...`)
    // does not recurse once per node and overflow the native stack.
    virtual void release_children(ast_detail::DeadList& /*out*/) {}
};

namespace ast_detail {
// The nodes that wait to be destroyed, the last one first. They are chained through the nodes themselves (a node that waits needs its type no
// more): a destructor may not fail, so it must not ask for memory, least of all when a compile ends because there was none.
class DeadList {
public:
    void add(ExprPtr& p) { if (Expr* n = p.release()) { n->next_dead = head_; head_ = n; } }
    ExprPtr take() { Expr* n = head_; if (n) { head_ = n->next_dead; n->ty = nullptr; } return ExprPtr(n); }
private:
    Expr* head_ = nullptr;
};
inline void take(DeadList& out, ExprPtr& p) { out.add(p); }
// Iterative teardown of `self`'s expression subtree. Called from the
// destructor body of every child-owning Expr node (before its members are
// destroyed): the children are detached onto an explicit worklist and freed
// one at a time, each after its own children have been detached, so the
// destructor recursion depth is O(1) regardless of tree shape. (Expression
// trees never own statements — a lambda's body lives in Program::funcs.)
inline void teardown(Expr& self) noexcept {
    DeadList work;
    self.release_children(work);
    while (ExprPtr n = work.take()) n->release_children(work);   // `n` is destroyed childless at the end of each round
}
} // namespace ast_detail

// Boilerplate for a child-owning Expr node: the destructor detaches the
// children iteratively. The move/copy operations stay deleted/implicit as
// before (nodes are only ever handled through ExprPtr).
#define EMBER_AST_ITERATIVE_TEARDOWN(T) \
    T() = default; \
    T(const T&) = delete; \
    T& operator=(const T&) = delete; \
    ~T() override { ast_detail::teardown(*this); }

struct IntLit final   : Expr { int64_t v;
    // true when sema produced this literal (a substituted const, a folded constexpr
    // call or enum variant) rather than the parser reading a source token. The
    // --debug Neg exemption (`-128` as an i8 literal) applies to source tokens only.
    bool computed = false;
    // written as a character literal 'A': typed u8 unless the context expects another integer type
    bool is_char = false;
    // decimal source literal above INT64_MAX: legal only where it becomes u64
    // (or as the operand of a minus that yields INT64_MIN); sema checks it.
    bool wide = false; };
struct FloatLit final : Expr { double v; bool is_f32 = false; };
struct BoolLit final  : Expr { bool v; };
struct NullLit final  : Expr {};  // typed null GC reference (`null`, adopts `*T`)
struct StringLit final: Expr { std::string s;            // slice<u8> to host rodata
    // baked by sema: stable storage address + length (Program::rodata_store
    // owns the bytes so the pointer stays valid as long as the JIT'd code is
    // callable, same lifetime contract as globals/dispatch table).
    // If the optional fixed-key XOR obfuscation is on
    // (Program::string_xor_key != 0; 0 = off), the stored bytes are XORed
    // with baked_key and codegen XORs them back inline into a
    // compiler-hidden temp frame slot (see codegen's alloc_str_temp) at
    // each use site. A one-byte XOR is obfuscation, not encryption.
    const uint8_t* baked_ptr = nullptr;
    int64_t baked_len = 0;
    uint8_t baked_key = 0;  // XOR key (0 = no encryption)
    bool encrypted = false;
    // Implicit conversion to a `string` handle (sema stamps these when this
    // literal appears where a `string` is expected - see sema.cpp's StringLit
    // check_expr case), mirroring how BinExpr::is_overload/overload_fn already
    // let sema resolve something an AST node can't self-determine and hand
    // codegen a native fn pointer to call. When set, codegen emits a
    // string_from_slice(ptr,len) call right after the slice above and uses
    // ITS result (an i64 string handle) as this expression's value instead.
    bool implicit_to_string = false;
    void* to_string_native_fn = nullptr;
    std::string to_string_native_name;
};
struct Ident final    : Expr { std::string name; };
struct BinExpr final  : Expr { enum class Op {
        Add,Sub,Mul,Div,Mod, And,Or,Xor,Shl,Shr,
        Eq,Neq,Lt,Le,Gt,Ge, LAnd,LOr } op;
    ExprPtr lhs, rhs;
    // operator-overload dispatch (docs/spec/TYPE_SYSTEM.md Section 7): if sema resolves this
    // BinExpr to a registered overload (vec3_add, etc.), codegen emits a native
    // call instead of inline arithmetic.
    bool is_overload = false;
    // Sema preserves the exact symbolic overload binding selected from the
    // OpOverloadTable. Codegen must not reverse-map fn: aliases can
    // share an address, and overload-only symbols need not exist in natives.
    // On its own, not in the node: hardly a program has one, and every other node of this kind (the most frequent) would carry 200 bytes for it.
    struct Overload { void* fn = nullptr; std::string name; Type ret; std::vector<Type> params; };
    std::unique_ptr<Overload> overload;   // set exactly when is_overload is
    EMBER_AST_ITERATIVE_TEARDOWN(BinExpr)
    void release_children(ast_detail::DeadList& o) override { ast_detail::take(o, lhs); ast_detail::take(o, rhs); }
};
struct UnaryExpr final: Expr { enum class Op { Neg,Not,BitNot } op; ExprPtr operand;
    EMBER_AST_ITERATIVE_TEARDOWN(UnaryExpr)
    void release_children(ast_detail::DeadList& o) override { ast_detail::take(o, operand); } };
struct CastExpr final : Expr { ExprPtr operand; std::shared_ptr<Type> to;
    // A whole number cast to a typed enum (`n as E`) that is not a constant: sema fills the
    // sorted, merged ranges of E's values and the trap text; every back end tests the number
    // against the ranges and traps (reason: bounds check) when none holds.
    // The ranges hold the values as 64-bit patterns in signed order (a value of a u64-backed enum
    // above i64's largest is negative here): use enum_cast_value_ok / enum_cast_test_ranges below.
    bool enum_check = false;
    std::vector<std::pair<int64_t, int64_t>> enum_ranges;
    std::string enum_trap;
    EMBER_AST_ITERATIVE_TEARDOWN(CastExpr)
    void release_children(ast_detail::DeadList& o) override { ast_detail::take(o, operand); } };
// `n as E` for a number known when compiling: is the number (its 64-bit pattern `bits`, read as unsigned when
// from_u64) a value of the enum? A u64 above i64's largest only equals a value of a u64-backed enum, and a negative
// number never equals one.
inline bool enum_cast_value_ok(const std::vector<std::pair<int64_t, int64_t>>& ranges, int64_t bits, bool from_u64, bool to_u64) {
    if (from_u64 != to_u64 && bits < 0) return false;
    for (auto& r : ranges) if (bits >= r.first && bits <= r.second) return true;
    return false;
}
// The ranges a back end tests the number of a run-time `n as E` against, for a number of from_bits bits (unsigned when
// from_uns): cut to what the number can hold. The compares are unsigned when from_uns, signed otherwise; every range
// returned is in order (lo <= hi) under that compare.
inline std::vector<std::pair<int64_t, int64_t>> enum_cast_test_ranges(const std::vector<std::pair<int64_t, int64_t>>& ranges,
                                                                      int from_bits, bool from_uns, bool to_u64) {
    std::vector<std::pair<int64_t, int64_t>> out;
    const bool from_u64 = from_uns && from_bits >= 64;
    if (from_u64 && to_u64) {   // both unsigned 64-bit: the patterns as they are, a range that crosses the sign cut in two
        for (auto r : ranges) {
            if (r.first < 0 && r.second >= 0) { out.emplace_back(0, r.second); out.emplace_back(r.first, -1); }
            else out.push_back(r);
        }
        return out;
    }
    int64_t tmin = from_uns ? 0 : (from_bits >= 64 ? INT64_MIN : -(int64_t(1) << (from_bits - 1)));
    const int64_t tmax = from_uns ? (from_bits >= 64 ? INT64_MAX : int64_t((uint64_t(1) << from_bits) - 1))
                                  : (from_bits >= 64 ? INT64_MAX : (int64_t(1) << (from_bits - 1)) - 1);
    if (to_u64 && tmin < 0) tmin = 0;   // a negative pattern of a u64-backed enum is a value above i64's largest
    for (auto r : ranges) {
        if (r.second < tmin || r.first > tmax) continue;
        out.emplace_back(std::max(r.first, tmin), std::min(r.second, tmax));
    }
    return out;
}
// v1.0 Tier 2 first-class function refs (docs/planning/plan_FUNCTION_REFS.md §3.1): `&fn_name`
// produces a function handle. Sema resolves the operand to a script fn slot,
// bakes it as an i64 literal (slot). NOT a runtime computation — a compile-time
// reification. `slot` is filled by sema; codegen emits `mov rax, imm64(slot)`.
//
// v1.0 Tier 2 cross-module handles: `&mod::fn` produces a CROSS-MODULE handle.
// The parser sets is_cross_module=true + module_alias + fn_name directly (the
// operand is null for the cross-module form). Sema resolves it against the
// host-provided ModuleExportTable, stamping cross_module_id/slot from the
// matched export. Codegen bakes the handle as `(1<<63)|(module_id<<32)|slot`
// — bit 63 is the cross-module flag (an intra-module handle is a bare slot,
// never has bit 63 set, so the two spaces never collide). The call-target
// guard tests bit 63 to route: clear -> intra-module allowlist (existing path);
// set -> look up the per-module handle-records table for the target module's
// dispatch table + allowlist + slot_count, validate, and dispatch via that
// table (a handle from module A is meaningless against module B's table).
struct FnHandleExpr final : Expr {
    ExprPtr operand;          // &fn: an Ident naming a script fn. &mod::fn: null.
    int slot = -1;            // intra-module slot (set by sema for &fn)
    // &mod::fn cross-module form (set by the parser, resolved by sema):
    bool is_cross_module = false;
    std::string module_alias;        // the `mod` in `&mod::fn`
    std::string fn_name;             // the `fn` in `&mod::fn`
    uint32_t cross_module_id = 0;    // target module's registry id (sema)
    int cross_module_slot = -1;      // target fn's slot in that module (sema)
    bool cross_module_unresolved = false;  // sema couldn't resolve (hard error for handles)
    // Red 7 (plan_IMPLICIT_ENVIRONMENTAL_KEYED_DISPATCH.md §9.7): the target
    // module's dispatch mode, stamped by sema from ModuleExport::dispatch_mode.
    // 0 = Identity (legacy), 1 = Keyed. Stored as a raw uint8_t (NOT the
    // DispatchMode enum) so ast.hpp does not need to include module_layout.hpp.
    // Codegen reads this to emit the correct cross-module handle dispatch path
    // (keyed resolve vs legacy allowlist+table) and to reject a legacy caller
    // linking to a keyed target.
    uint8_t cross_module_target_mode = 0;  // DispatchMode::Identity = 0
    EMBER_AST_ITERATIVE_TEARDOWN(FnHandleExpr)
    void release_children(ast_detail::DeadList& o) override { ast_detail::take(o, operand); }
};
struct CallExpr final : Expr { std::string name; std::vector<ExprPtr> args;
                         // sema-resolved target (native fn ptr or script slot)
                         bool is_native = false; void* native_fn = nullptr;
                         // Exact native-table key selected by sema. This is the
                         // portable .em identity; never recover it from fn_ptr.
                         std::string native_binding_name;
                         int script_slot = -1;
                         // v0.5 cross-module: non-empty module_alias = a `mod::fn()` call.
                         // Sema resolves it against the linked-module export table; if the
                         // module/fn is not yet registered it's an unresolved external (deferred
                         // trap, docs/MODULES.md §5). codegen stamps cross_module_id/slot when
                         // resolved (kind-2 call site); unresolved stays -1 (trap stub).
                         std::string module_alias;       // empty = same-module call
                         bool root_qualified = false;    // leading '::': always resolves at top level, skipping namespace/local lookup
                         int cross_module_id = -1;        // registry module_id (resolved)
                         int cross_module_slot = -1;     // target fn's slot in that module
                         bool cross_module_unresolved = false; // sema couldn't resolve (deferred trap)
                         // Red 7 (plan_IMPLICIT_ENVIRONMENTAL_KEYED_DISPATCH.md §9.7):
                         // the target module's dispatch mode, stamped by sema
                         // from ModuleExport::dispatch_mode. 0 = Identity
                         // (legacy), 1 = Keyed. Stored as a raw uint8_t (NOT
                         // the DispatchMode enum) so ast.hpp does not need to
                         // include module_layout.hpp. Codegen reads this to
                         // emit the correct cross-module call path (keyed
                         // resolve vs legacy registry-hop) and to reject a
                         // legacy caller linking to a keyed target.
                         uint8_t cross_module_target_mode = 0;  // DispatchMode::Identity = 0
                         // method-call sugar: obj.method(args) desugars to
                         // method(obj, args) - receiver becomes arg[0]. Null
                         // for free-function calls. (docs/spec/BINDING_API.md Section 3)
                         ExprPtr receiver;
                         // compile-time assertion folding (sema.cpp's
                         // CallExpr check): set when this call is one of
                         // the assert_eq_* natives AND both arguments folded to
                         // compile-time constants that compare EQUAL - codegen
                         // emits nothing at all for this call (a mismatch is a
                         // sema compile error instead, never reaches codegen).
                         bool elided = false;
                         // `x.len()` on a slice/array/string literal, resolved to the
                         // length by sema's post-check pass (only when a struct has a
                         // callable `len` field, so the pre-check rewrite was skipped).
                         bool len_pending = false;
                         // v1.0 Tier 2 first-class call: `indirect_target(args)` — a call
                         // through a RUNTIME i64 handle, not a compile-time-known name. Sema
                         // types indirect_target as a fn handle, sets is_indirect=true;
                         // codegen validates the handle against the registered-fn allowlist
                         // (REDSHELL guard #6, plan §5) before dispatching via
                         // `call [dispatch_base + handle*8]`. Mutually exclusive with
                         // is_native / script_slot / module_alias being set (sema asserts).
                         ExprPtr indirect_target;
                         bool is_indirect = false;
                         // Lambda call (#20): `f(args)` where f is a lambda-typed
                         // local. Sema sets is_lambda_call + moves the lambda Ident
                         // into lambda_target. Codegen loads the 16-byte value
                         // {slot, env_ptr}, prepends env_ptr as the hidden first
                         // arg (the synthetic fn's __env param), validates the slot
                         // via the existing call-target guard, and dispatches
                         // through the dispatch table. Mutually exclusive with
                         // is_native / script_slot / module_alias / is_indirect.
                         ExprPtr lambda_target;
                         bool is_lambda_call = false;
                         // GA-LANG-14: a bounded-list builtin call (`len`/`cap`) handled by sema; the
                         // lowered expression replaces this node before lowering (see Checker::tc_swap).
                         ExprPtr tc_lowered;
    EMBER_AST_ITERATIVE_TEARDOWN(CallExpr)
    void release_children(ast_detail::DeadList& o) override {
        for (auto& a : args) ast_detail::take(o, a);
        ast_detail::take(o, receiver); ast_detail::take(o, indirect_target); ast_detail::take(o, lambda_target);
        ast_detail::take(o, tc_lowered);
    } };
struct IndexExpr final: Expr { ExprPtr base, index;
                         // `grid[x, y, z]` (console @grid): the indexes after the first. The console's pre-pass turns the whole expression into
                         // a plain call before sema; elsewhere sema refuses it.
                         std::vector<ExprPtr> more;
                         // compile-time bounds folding (sema.cpp's IndexExpr
                         // check): set when `index` folded to a compile-time
                         // constant. Codegen uses this + the base's type (fixed
                         // array vs. slice) to decide whether a runtime bounds
                         // check is still needed - a constant index against a
                         // fixed-size array T[N] was already range-checked by
                         // sema (out-of-range is a compile error, never reaches
                         // codegen), so that ONE combination needs no runtime
                         // check at all. A slice's length is runtime-only even
                         // for a constant index, so this flag alone is not
                         // sufficient - codegen still checks bt->is_slice too.
                         bool index_is_const = false;
                         int64_t index_const_value = 0;
                         bool tc_list = false;   // GA-LANG-14 phase 2: the base was rewritten from a growable list (`xs[i]` -> `xs.s[0].v[i]`)
                         // `m[k]` of a map whose values are texts is a view of the map's letters, `letters[v.a .. v.e]`: sema builds it here and
                         // Checker::tc_swap puts it in the place of this node before lowering (like a CallExpr's tc_lowered).
                         ExprPtr tc_lowered;
    EMBER_AST_ITERATIVE_TEARDOWN(IndexExpr)
    void release_children(ast_detail::DeadList& o) override { ast_detail::take(o, base); ast_detail::take(o, index); ast_detail::take(o, tc_lowered); } };
struct FieldExpr final: Expr { ExprPtr base; std::string field;
    // `len(x)` / `x.len()` / `x.len` on a slice, fixed array or string literal
    // (GA-LANG-04). Sema's len rewrite turns the calls into a FieldExpr with
    // from_len_call set; check_expr sets is_len when the base is a slice (the
    // length is a load of the fat pointer's second word) or a fixed array /
    // string literal (len_const >= 0 is the compile-time constant).
    bool from_len_call = false;
    bool tc_internal = false;   // GA-LANG-14: compiler-generated access to a bounded list's `len` / `items`
    bool is_len = false;
    int64_t len_const = -1;
    EMBER_AST_ITERATIVE_TEARDOWN(FieldExpr)
    void release_children(ast_detail::DeadList& o) override { ast_detail::take(o, base); } };
struct ViewExpr final : Expr { ExprPtr base;              // arr[..]
    // GA-LANG-04 sub-slice: base[lo..hi], base[lo..], base[..hi]. Plain base[..]
    // has lo == hi == null. bounds_proven: base is a fixed array and every
    // written bound folded in range (lo_const/hi_const hold the folded values,
    // a missing lo is 0, a missing hi is N); no runtime check is emitted.
    ExprPtr lo, hi;
    bool bounds_proven = false;
    int64_t lo_const = 0, hi_const = 0;
    // set by sema when this view is the direct base of an IndexExpr, so no slice value outlives the access.
    bool indexed = false;
    EMBER_AST_ITERATIVE_TEARDOWN(ViewExpr)
    void release_children(ast_detail::DeadList& o) override {
        ast_detail::take(o, base); ast_detail::take(o, lo); ast_detail::take(o, hi); } };
struct AssignExpr final: Expr { ExprPtr target; std::optional<BinExpr::Op> compound; ExprPtr value; bool postfix = false;
    // compiler-generated initializer store (typed-containers desugar); a deep-const rule exempts it.
    bool tc_init_store = false;
    EMBER_AST_ITERATIVE_TEARDOWN(AssignExpr)
    void release_children(ast_detail::DeadList& o) override { ast_detail::take(o, target); ast_detail::take(o, value); } };
struct TernaryExpr final: Expr { ExprPtr cond, then_e, else_e;
    EMBER_AST_ITERATIVE_TEARDOWN(TernaryExpr)
    void release_children(ast_detail::DeadList& o) override {
        ast_detail::take(o, cond); ast_detail::take(o, then_e); ast_detail::take(o, else_e); } };
struct SizeofExpr final: Expr { std::shared_ptr<Type> ty; uint64_t resolved = 0; };
struct OffsetofExpr final: Expr { std::shared_ptr<Type> ty; std::string field; uint64_t resolved = 0; };
struct StructLit final : Expr { std::string type_name; std::vector<std::pair<std::string,ExprPtr>> fields;
    EMBER_AST_ITERATIVE_TEARDOWN(StructLit)
    void release_children(ast_detail::DeadList& o) override { for (auto& f : fields) ast_detail::take(o, f.second); } };
// Array literal `[ expr, expr, ... ]` as a first-class expression (chunk c2).
// Parsed in the PRIMARY position (parse_primary's LBracket case); the postfix
// `[` at parse_postfix stays the index/view operator, so `arr[0]` still indexes
// and `[1,2,3]` at an expression start constructs a literal. The element type
// is carried on `->ty` after sema; for a fixed-array literal the array Type is
// on `->ty`, for a slice literal the slice Type is on `->ty` too. Sema requires
// a declared target type at the let-init / arg site (v1 does not infer array
// types from elements), so an ArrayLit never reaches codegen without `->ty`
// already baked to the full array/slice Type.
struct ArrayLit final : Expr { std::vector<ExprPtr> elements;
    // 0 = ordinary list; >0 = repeat literal `[elements[0]; repeat]` (elements.size() == 1).
    uint32_t repeat = 0;
    EMBER_AST_ITERATIVE_TEARDOWN(ArrayLit)
    void release_children(ast_detail::DeadList& o) override { for (auto& e : elements) ast_detail::take(o, e); } };
// E::A - enum-variant access. Exists only between parse and sema's check_expr:
// sema rewrites this node IN PLACE to an IntLit carrying the variant's i32
// value (see docs/planning/plan_ENUMS.md Section 5 - the switch case-value literal-check
// at sema.cpp's SwitchStmt requires an IntLit by the time check_expr
// returns, so the rewrite happens in sema, not as a codegen pre-pass).
struct EnumAccessExpr final : Expr { std::string enum_name; std::string variant; };
// Tier 3 script-visible GC heap allocation: `new T { f: e, ... }` or `new T(a0, ...)`.
// Returns `*T` (is_gc_ref=true, elem=T). Managed by GcHeap with precise RefMap.
struct NewExpr final : Expr {
    std::shared_ptr<Type> alloc_ty;
    bool is_braced = false;
    std::vector<std::pair<std::string, ExprPtr>> fields;
    std::vector<ExprPtr> args;
    EMBER_AST_ITERATIVE_TEARDOWN(NewExpr)
    void release_children(ast_detail::DeadList& o) override {
        for (auto& f : fields) ast_detail::take(o, f.second);
        for (auto& a : args) ast_detail::take(o, a);
    }
};
// Dereference of a GC heap reference (`*expr`), usable as both rvalue and lvalue.
struct DerefExpr final : Expr {
    ExprPtr operand;
    EMBER_AST_ITERATIVE_TEARDOWN(DerefExpr)
    void release_children(ast_detail::DeadList& o) override { ast_detail::take(o, operand); }
};
// LambdaExpr is defined below (after Param) — it carries declared params.

// statements
struct Stmt : Node {};
using StmtPtr = std::unique_ptr<Stmt>;

struct Block { std::vector<StmtPtr> stmts; };

struct ExprStmt final : Stmt { ExprPtr expr; };
struct LetStmt final  : Stmt { std::string name; std::shared_ptr<Type> ty; ExprPtr init; bool is_auto; bool is_const; bool is_byref_cell = false;
    bool tc_list_local = false;   // GA-LANG-14 phase 2: generated from `let xs: T[..]`: a reference to the hidden global place of the list
    // declared with the `const` keyword (is_const is also true for a non-mut `let`). Only a
    // `const` binding is deeply immutable (GA-SAFE-01a); a non-mut `let` aggregate stays writable.
    bool const_kw = false;
    // GA-LANG-16 `for (i in a..b)` / `a..=b`, desugared by the parser to a plain `for`:
    //  range_var   1 = the loop variable of a..b, 2 = of a..=b (assigning to it is an error);
    //  range_bound this is the hoisted upper bound (an integer is required);
    //  adopt_from  an untyped integer literal initializer takes the type of this variable.
    uint8_t range_var = 0; bool range_bound = false; std::string adopt_from; };
struct DeleteStmt final : Stmt { ExprPtr expr; };
struct IfStmt final   : Stmt { ExprPtr cond; Block then_b; bool has_else=false; Block else_b;
    bool assert_if = false;   // GA-LANG-08: made by sema from `assert(cond[, text])` (cond errors say so)
    // An `else if` chain is stored as nested IfStmts (each else_b holds the
    // next arm), and the parser builds it iteratively, so the chain length is
    // not bounded by parser recursion. Unlink the chain iteratively here so
    // destroying a long chain does not recurse once per arm.
    IfStmt() = default;
    IfStmt(const IfStmt&) = delete;
    IfStmt& operator=(const IfStmt&) = delete;
    ~IfStmt() override {
        std::vector<StmtPtr> chain;
        Block* b = &else_b;
        while (b->stmts.size() == 1) {
            auto* next = dynamic_cast<IfStmt*>(b->stmts[0].get());
            if (!next) break;
            chain.push_back(std::move(b->stmts[0]));
            b->stmts.clear();
            b = &next->else_b;
        }
        // each element of `chain` now has an empty else_b (except the last,
        // whose else_b is not an else-if), so destroying them is O(1) deep.
    }
};
struct WhileStmt final: Stmt { ExprPtr cond; Block body; };
struct ForStmt final  : Stmt { std::unique_ptr<LetStmt> init; ExprPtr cond; ExprPtr step; Block body; };
struct DoWhileStmt final:Stmt { Block body; ExprPtr cond; };
// Tier 1: for-each over a slice T[]. `iter` must be a slice; `var` gets the
// element type. Desugared by codegen to a while loop with indexing.
//
// iterable() hook (Tier 1): for-each generalizes beyond slices to any
// registered iterable. Two iterable kinds are recognized today:
//   1. a slice T[]           -> tree-walker ptr+len indexing (the shipped path)
//   2. an array<T> handle    -> an opaque i64 from the array extension, lowered
//                               to array_length(h) + array_get_*(h, i) natives
// `array_elem_ty` is set by sema ONLY for the array-handle case (case 2): it
// is the inferred element type (u8/f32/i64) used to select the array_get_*
// variant in codegen. It is null for the slice case, where the element type
// comes from iter->ty->elem. Future iterables (map, host collections)
// register through the same hook surface (see sema.cpp's ForEachStmt check +
// the array_elem_ty inference); only the array case is implemented now.
//
// Generalized hook (map + host collections): sema classifies the iterable into
// an IterableKind. Slice = ptr+len indexing. Array = array_length/array_get_*.
// Map and Host are lowered by codegen/thin_lower exactly like Array but with
// the descriptor's natives: `len_native(h)` and `get_native(h, i)` (i in
// [0,len)). Map yields i64 keys in ascending (sorted) key order via
// map_length/map_key_at. Host collections register a HostIterable descriptor
// (register_host_iterable) naming their constructor native (the provenance
// anchor sema uses to prove a handle is of that type), length native, element
// getter native, and element primitive type. For Map/Host, array_elem_ty is
// also set to the element type so frame-size/cost code treats them uniformly.
enum class IterableKind { Slice, Array, Map, Host };
struct HostIterable {
    std::string ctor_native;   // e.g. "map_new": a call to this mints the handle
    std::string len_native;    // i64 len(handle)
    std::string get_native;    // elem get(handle, i64 index)
    Prim elem_prim = Prim::I64;
};
// Register a host iterable (process-wide, idempotent per ctor_native). The map
// descriptor is pre-registered. Returns false if ctor_native is empty.
bool register_host_iterable(const HostIterable& d);
// Lookup by constructor native name; nullptr if none.
const HostIterable* find_host_iterable_by_ctor(const std::string& ctor_native);
struct ForEachStmt final: Stmt { std::string var; std::string var2; /* `for (k, v in m)`, `for (i, x in xs)`: the second name; empty for the one-name form */ ExprPtr iter; Block body; const Type* array_elem_ty = nullptr;
    IterableKind kind = IterableKind::Slice;
    // len_native/get_native: set for Map/Host kinds (empty otherwise)
    std::string len_native, get_native; };
struct ReturnStmt final:Stmt { ExprPtr value; };          // nullptr = void return
struct BreakStmt final: Stmt {};
struct ContinueStmt final:Stmt {};
struct DeferStmt final : Stmt { ExprPtr expr; };
struct BlockStmt final: Stmt { Block block;
    // Made by sema for ONE statement on a list or a map (a walk, push, put, copy ...): the temporaries it keeps in the
    // frame are dead when the block ends, so the lowering may give the same bytes to the next such statement.
    bool tc_scope = false; };
// one `case EXPR: stmts...` or `default: stmts...` clause. `value` is null
// iff is_default. Sema requires each nonempty body to end in `break` or
// `return`, so implicit fallthrough never reaches codegen.
// GA-LANG-07 stage 2: a case/arm may list several values (`case 1 | 2:`) and inclusive
// ranges (`case 0..=9:`). `value` / `value_hi` is the first item (`value_hi` set = range
// value..=value_hi); `alts` holds the further items in source order.
struct PatAlt { ExprPtr lo; ExprPtr hi; };   // hi null = a single value
struct SwitchCase { ExprPtr value; bool is_default = false; Block body; ExprPtr value_hi; std::vector<PatAlt> alts; };
struct SwitchStmt final: Stmt { ExprPtr subject; std::vector<SwitchCase> cases; };

// Tier 1: match — pattern matching. Like switch but without break (each arm
// is a separate branch) and with => syntax. Patterns: integer literals,
// bool literals, `_` (wildcard/default). No struct destructure in v1.
// Tier 1 struct destructure + match guards. A match arm can have a struct
// destructure pattern (Point{x, y} or Point{x: 0, y: 0}) + an optional guard
// (Point{x, y} if x > 0 => ...). The pattern captures fields as locals +
// matches literal field values. The guard is a bool expr over the captures.
struct StructPatternField { std::string name; ExprPtr literal; };  // literal = null means capture-only
struct StructPattern { std::string struct_name; std::vector<StructPatternField> fields; };
struct MatchArm {
    ExprPtr pattern;          // IntLit/BoolLit for literal patterns (existing)
    ExprPtr pattern_hi;       // GA-LANG-07: set = the first item is the range pattern..=pattern_hi
    std::vector<PatAlt> alts; // GA-LANG-07: further `| item` alternatives, in source order
    bool is_wildcard = false;
    StructPattern struct_pat;  // used when pattern is a struct destructure (struct_name non-empty)
    bool has_struct_pat = false;
    ExprPtr guard;             // optional guard expr (null = no guard)
    Block body;
};
struct MatchStmt final : Stmt { ExprPtr subject; std::vector<MatchArm> arms; };
// Tier 1: static_assert(cond, "msg") — a compile-time assertion. Sema folds
// `cond` (constexpr calls + enum variants are already IntLits by the time the
// statement check runs, so the same try_eval_const_bool that powers assert_eq
// folding applies) and resolves it NOW: true -> elided (codegen emits nothing,
// the statement is a pure compile-time check); false -> a sema compile error
// carrying `msg`; not-foldable -> a sema compile error ("condition must be a
// compile-time constant"). Valid both inside a function body (parsed by
// parse_stmt, checked in check_stmt) and at top level (parsed in parse_program,
// stored on Program::static_asserts, checked in a dedicated sema pass). Produces
// NO runtime code in either position.
// Tier 4: in-language exceptions (try/catch/throw). A
// `try { ... } catch (name[: ErrKind]) { ... } ...` establishes one or more
// catch handlers for the try body; a `throw expr;` raises an exception (an
// integer value with tag 0, or a typed-enum value with its non-zero runtime
// enum tag) that unwinds to the nearest matching catch. Untyped `catch (name)`
// is a catch-all binding `name` as i64; filtered `catch (name: ErrKind)` matches
// only throws carrying ErrKind's tag and binds `name` as ErrKind. Unmatched
// errors re-throw (preserving value and tag) after running enclosing defers.
// The unwind is a JIT-emitted setjmp/longjmp over a per-context stack of save buffers
// (context_t::catch_bufs); a throw with no enclosing try falls through to the host
// checkpoint as a TrapReason::UnhandledThrow (a recoverable runtime trap, not a sema
// error — the script may legitimately throw from a function with no try, expecting a
// host-level caller to handle it, exactly like a runtime_error).
struct CatchClause { std::string name; std::shared_ptr<Type> type; Block body; Loc loc; };
struct TryCatchStmt final : Stmt { Block try_body; std::vector<CatchClause> catches; };
// GA-LANG-15: non-zero runtime type tag for a typed enum used in throw/catch.
// FNV-1a 64-bit hash of the enum's canonical (namespace-qualified) name.
// Tag 0 is reserved for plain integer throws (matched only by untyped catch).
inline int64_t enum_error_tag(const std::string& enum_name) {
    uint64_t h = 14695981039346656037ULL;
    for (unsigned char c : enum_name) {
        h ^= uint64_t(c);
        h *= 1099511628211ULL;
    }
    return (h == 0) ? 1 : static_cast<int64_t>(h);
}
struct ThrowStmt final    : Stmt { ExprPtr value;
    // GA-LANG-08: sema's rewrite of `assert(cond[, "text"])` is `if (!(cond)) { <this> }`: a ThrowStmt with no
    // value that traps (TrapReason::AssertFailed, never caught by try/catch) with `assert_detail`.
    bool assert_trap = false; std::string assert_detail; };
// Coroutines / yield (#21): `yield expr;` suspends the coroutine and emits
// `expr` as the next() value. Sema marks a fn containing yield as a coroutine
// (FuncDecl::is_coroutine). The yield value's type must match the coroutine's
// yield type (FuncDecl::coroutine_yield_type). value is null for a void yield.
struct YieldStmt final : Stmt { ExprPtr value; };
struct StaticAssertStmt final : Stmt { ExprPtr cond; std::string msg; };

// Tier 1 namespace: `namespace Name { fn... global... struct... enum... }`.
// A namespace is a naming prefix — its members are qualified as `Name::member`.
// The parser flattens a namespace decl into the Program's existing vectors,
// stamping each member's `ns` field with the namespace name. Sema resolves
// `Name::member` calls/accesses against the qualified slot/global table.
struct NamespaceDecl {
    std::string name;
    Loc loc;
};

// declarations
// A literal default value for a parameter (v1: literals only - arbitrary
// expression defaults would need either a generic AST-clone mechanism
// (ExprPtr is a unique_ptr, not trivially copyable) or re-evaluating a
// stored expression fresh at each call site, risking out-of-scope names).
// Mirrors IntLit/FloatLit/BoolLit/StringLit's shapes closely enough that
// sema can synthesize a fresh literal AST node directly from this at each
// call site missing the argument.
struct DefaultValue {
    enum class Kind { None, Int, Float, Bool, String } kind = Kind::None;
    int64_t     i = 0;           // Kind::Int
    double      f = 0.0;         // Kind::Float
    bool        f_is_f32 = false;// Kind::Float - mirrors FloatLit::is_f32
    bool        b = false;       // Kind::Bool
    bool        wide = false;    // Kind::Int - decimal literal > INT64_MAX (legal only as u64, or -INT64_MIN for i64)
    bool        neg = false;     // Kind::Int - negated wide literal (for exact diagnostics)
    std::string s;                // Kind::String
};
struct Param { std::string name; std::shared_ptr<Type> ty; DefaultValue default_val; Loc loc; bool is_byref_cell = false; };
struct Annotation { std::string name; std::vector<std::string> args; std::vector<bool> arg_is_ident; uint32_t line = 0, col = 0; };
// GA-LANG-16: `x: i64 = 3;` in a struct declaration gives the field a default (a bare literal, like a
// parameter default): a struct literal that leaves the field out gets it. Zero-initialised
// variables (`let p: P;`, globals without an initializer) stay all-zero.
struct FieldDecl { std::string name; std::shared_ptr<Type> ty; DefaultValue default_val; Loc loc{}; };

// Lambda expression `fn(params) -> ret { body }` (#20, by-value capture).
// The parser creates a synthetic FuncDecl `__lambda_N` for the body (added to
// prog.funcs so it gets a dispatch slot + is compiled), and the LambdaExpr
// references it by name. Sema determines the captures (outer-scope vars
// referenced in the body), builds the env layout, prepends a hidden `__env`
// i64 param to the synthetic fn, and stamps the slot. Codegen materializes the
// env (a frame temp holding the captured values) at the creation site and
// emits the 16-byte value {slot, env_ptr}. captures/capture_types/
// capture_offsets/env_size are filled by sema; codegen of the synthetic fn
// reads them to load captures from [env_ptr + offset].
struct LambdaExpr final : Expr {
    std::vector<Param> params;          // declared params (NOT the hidden env param)
    std::shared_ptr<Type> ret;          // declared return type
    std::string synthetic_fn_name;      // the `__lambda_N` fn in prog.funcs (owns the body)
    int slot = -1;                      // sema: dispatch slot of the synthetic fn
    std::vector<std::string> captures;              // capture names in env order (sema)
    std::vector<std::shared_ptr<Type>> capture_types;// capture types (sema)
    std::vector<int32_t> capture_offsets;            // byte offsets within env (sema)
    int32_t env_size = 0;                             // total env bytes (sema)
    // #20 by-reference capture: names explicitly marked by-ref in an optional
    // capture list `[&x, &y]` before the `fn` keyword (parser fills this). A
    // by-ref capture's env slot holds a POINTER to the captured variable's
    // storage (not a copy of its value), so a mutation of the variable AFTER
    // the lambda is created is visible inside the body (and a write inside the
    // body mutates the original). The env is GC-managed (use_gc_env path) so it
    // outlives the creating frame; the pointed-to storage is a frame slot, so a
    // by-ref capture is only valid while the creating frame is alive (the same
    // lifetime constraint as C++ `[&x]` capture of a stack local) — the GC keeps
    // the env reachable; it does NOT extend the pointed-to local's lifetime.
    std::vector<std::string> ref_capture_names;       // names marked `&` in the capture list (parser)
    std::vector<bool> capture_by_ref;                 // per-capture by-ref flag, parallel to `captures` (sema)
    // Byte offsets within the GC lambda env that hold GC pointers (by-ref
    // shared mutable cell pointers + any captured `*T` values). Filled by sema
    // so codegen allocates the env with a precise RefMap.
    std::vector<uint32_t> env_ref_offsets;
};

struct FuncDecl {
    std::string name;
    std::vector<Param> params;
    std::shared_ptr<Type> ret;
    std::vector<Annotation> annotations;
    Block body;
    Loc loc;
    int slot = -1;                 // sema-assigned dispatch slot
    std::string ns;               // namespace prefix ("" = top-level; "Foo" = inside namespace Foo)
    // Lexical namespace (parser-stamped). Equals `ns` for a declared fn; for a lifted
    // lambda body (`ns` is empty so its synthetic name stays a bare key) it is the
    // namespace the lambda was written in. Used only to resolve bare GLOBAL names.
    std::string lex_ns;
    // F1 visibility (docs/spec/SPEC_AUDIT_2026-07-10.md F1): is this fn part of
    // the module's EXPORTED surface (published to the .em name table / the JIT
    // export table, callable cross-module via `mod::fn()`), or a module-private
    // internal helper? Backward-compat decision: a bare `fn` is EXPORTED by
    // default (preserves every existing cross-module test/demo that uses bare
    // `fn` and calls across modules); `priv fn` opts OUT of the export surface.
    // Intra-module visibility is unchanged - a `priv fn` is still callable from
    // its own module; it is simply not published to other modules. The CLI /
    // native `engine.define` surface is unaffected (pub/priv is a script-module
    // bundling concern, not a native-binding concern).
    bool is_exported = true;
    // constexpr fn (Tier 1 feature): a fn declared `constexpr` CAN be
    // const-evaluated at sema time when called with all-constant arguments.
    // The call site is then rewritten IN PLACE to an IntLit carrying the
    // folded result (mirroring lower_enum_access_expr's EnumAccessExpr ->
    // IntLit rewrite), so downstream consumers (case labels, global inits,
    // codegen const-fold) see the literal directly. A constexpr fn may ALSO
    // be called at runtime with non-constant args — it is a normal fn that
    // CAN be const-evaluated, not one that MUST be. If any arg is not
    // constant, the call is left as a normal runtime call (no error).
    bool is_constexpr = false;
    // Lambdas with by-value capture (#20): this fn is a lambda body (a
    // synthetic `__lambda_N` created by the parser). params[0] is the hidden
    // `__env` i64 pointer (prepended by sema); params[1..] are the declared
    // params. The capture metadata lets codegen load captures from
    // [env_ptr + offset] when compiling this fn's body. Set by sema when it
    // processes the corresponding LambdaExpr.
    bool is_lambda = false;
    std::vector<std::string> lambda_captures;              // capture names in env order
    std::vector<std::shared_ptr<Type>> lambda_capture_types;// capture types
    std::vector<int32_t> lambda_capture_offsets;           // byte offsets within env
    int32_t env_size = 0;                                  // total env bytes
    // #20 by-reference capture: per-capture by-ref flag, parallel to
    // lambda_captures. A by-ref capture's env slot holds a pointer to the
    // captured variable's storage; codegen double-dereferences on read and
    // stores-through on write. Set by sema from the LambdaExpr's ref_capture_names.
    std::vector<bool> lambda_capture_by_ref;
    // Security repair (lambda decoy): set by sema when it prepends the hidden
    // `__env` param. Sema's readiness / re-check guards key on this flag,
    // never on a param NAME: a user param named `__env` must never pass for
    // the hidden env (sema also rejects user names starting with "__").
    bool env_param_prepended = false;
    // Security repair (K1-LAMBDA-ENV-UAR): sema sets this when a lambda value
    // that may carry a capture environment escapes this fn's frame (stored in
    // a global, returned, passed to a retaining or opaque callee). Without GC
    // lambda environments the env is a temp in the CREATING frame and dangles
    // once that frame returns (the captured words - including captured fn
    // handles - then read back attacker-controlled stack data). Lowering /
    // codegen must refuse to compile a fn with this flag set unless
    // CodeGenCtx::use_gc_env is true.
    bool lambda_env_escapes = false;
    // Coroutines / yield (#21): a fn containing `yield` is a coroutine. A
    // coroutine is called via a special path that returns a coroutine handle;
    // next() resumes it. is_coroutine is set by sema when it detects a yield.
    // coroutine_yield_type is the type yielded by `yield expr;` (the value
    // next() returns). The fn's ret type is the final-return type (what a
    // plain `return` produces; a finished coroutine yields no more values).
    bool is_coroutine = false;
    std::shared_ptr<Type> coroutine_yield_type;
};

struct StructDecl {
    std::string name;
    std::vector<FieldDecl> fields;
    std::vector<Annotation> annotations;
    Loc loc;
    bool synthesized = false;   // GA-LANG-14: parser-made backing struct of a bounded list `T[..N]`
};

struct GlobalDecl {
    std::string name;
    std::shared_ptr<Type> ty;
    ExprPtr init;
    Loc loc;
    bool is_const = false;
    std::vector<int64_t> grid;    // `@grid(w, h, d)` (console shaders): the sides of the array, 1 to 3 numbers; empty = none
    std::string ns;               // namespace prefix ("" = top-level)
    // Canonical key of this global everywhere (sema globals map, host globals
    // layout / GlobalsBlock maps, load-time initializer, .em/IR lowering):
    // `Ns::name` for a global inside `namespace Ns`, bare `name` at top level.
    std::string key() const { return ns.empty() ? name : ns + "::" + name; }
};

// v0.5 live-module link declaration (docs/MODULES.md §6). `link "foo.em" as foo;`
// loads+registers a .em bundle at init; `link "foo" as foo;` links to an
// already-registered module. `as alias` is optional sugar (defaults to the
// module name / the file stem). Distinct from textual `import "path";` which
// inlines source before lexing (docs/BUNDLING_AND_EM_MODULES.md §1.1).
struct LinkDecl {
    std::string target;      // module name OR .em file path
    std::string alias;       // the name scripts use (foo in foo::bar())
    bool is_file = false;     // true = target is a .em path (load it); false = link to registered
    Loc loc;
};

// Tier 1 script-side `enum` (docs/planning/plan_ENUMS.md). An enum is a set of named i32
// compile-time constants; an enum value IS an i32 (no new Type shape).
// `explicit_value` is nullptr iff the variant has no `= value` (auto-
// increment from the previous variant). It is a constexpr-foldable integer
// expression (IntLit / -IntLit / BinExpr-of-literals - the restricted set
// try_eval_const_i64 already folds); the parser stores the raw expr, sema
// folds + range-checks + fills `resolved`. `resolved` is the variant's final
// i32 value, available to EnumAccessExpr resolution (sema's enum-resolution
// pass runs before any function body is checked).
struct EnumVariantField {
    std::string name;
    std::shared_ptr<Type> ty;
    Loc loc;
};
struct EnumVariant {
    std::string name;
    ExprPtr explicit_value;
    std::vector<EnumVariantField> fields;
    bool has_payload = false;
    Loc loc;
    int64_t resolved = 0;
};
struct EnumDecl {
    std::string name;
    std::vector<EnumVariant> variants;
    Loc loc;
    // Tier 1 typed enums (docs/planning/plan_ENUMS.md §6): `enum E : T { ... }`
    // declares E as a real type backed by the integer T. null = untyped (the
    // original v1 shape — variants are plain i32 constants, E is NOT a type);
    // non-null = typed (E is a type, a Color-typed binding accepts only
    // Color::Variant values, int->enum is rejected, enum->int widens).
    std::shared_ptr<Type> backing_type;
    bool is_typed() const { return backing_type != nullptr; }
    // GA-LANG-13: tagged-union payload enum if any variant carries `{ ... }`.
    bool is_payload() const {
        for (const auto& v : variants) if (v.has_payload) return true;
        return false;
    }
};

// GA-LANG-03: a user-written qualified type name (`M::P`) and where it was
// written; sema validates each against the declared structs/enums.
struct QualifiedTypeRef { std::string name; Loc loc; };

struct Program {
    std::vector<StructDecl> structs;
    std::vector<GlobalDecl> globals;
    std::vector<FuncDecl> funcs;
    std::vector<LinkDecl> links;   // v0.5 live-module link declarations (docs/MODULES.md §6)
    std::vector<EnumDecl> enums;   // Tier 1 script-side enums (docs/planning/plan_ENUMS.md)
    std::vector<StaticAssertStmt> static_asserts;  // Tier 1 top-level static_assert (in-body ones live inside their fn's Block)
    std::vector<QualifiedTypeRef> qualified_type_refs;  // GA-LANG-03
    // Calls the author wrote to a compiler-internal `__ember_*` name: the script cannot call them (sema reports "unknown function").
    struct HiddenNameCall { std::string name; Loc loc; const CallExpr* call; };
    std::vector<HiddenNameCall> hidden_name_calls;
    // Bare array/list/repeat size names that resolved to a global/namespace `const` while a local
    // or parameter of the same name was already in scope. Sema reports each as a warning.
    struct SizeShadowRef { std::string name; std::string const_key; uint32_t value; Loc loc; };
    std::vector<SizeShadowRef> size_shadow_refs;
    // The name a list is called at an index position, for the message of an index out of range: key (line << 32 | col) of the index
    // expression, value "nums" or "level.walls"; "" when two lists are indexed at one position (the old text stays). Only growable and
    // bounded lists are noted; arrays and slices keep the plain message.
    std::unordered_map<uint64_t, std::string> index_names;
    std::vector<NamespaceDecl> namespaces;         // Tier 1 namespace decls (members are flattened into funcs/globals/structs/enums with ns prefix)
    // type store: owns synthesized Types created by sema (slices, adapted
    // literal types) so the raw `ty` pointers stashed on AST nodes survive
    // until codegen finishes (sema's local Checker would otherwise free them).
    std::vector<std::shared_ptr<Type>> type_store;
    // rodata store: owns the byte buffers for string literals (StringLit::
    // baked_ptr points into these) so they outlive sema, same as type_store.
    std::vector<std::shared_ptr<std::string>> rodata_store;
    // per-compile one-byte key for the optional string-literal XOR
    // obfuscation (not encryption). Nonzero = literals are XORed in rodata
    // and codegen XORs them back inline into a compiler-hidden temp frame
    // slot at each use site. The host sets this before sema; 0 (the
    // default) leaves literals as plain bytes.
    uint8_t string_xor_key = 0;
    // Set by sema whenever the program uses Tier 3 GC heap constructs
    // (`new`, `delete`, `*T` GC refs, or GC-boxed by-ref lambda cells), so
    // hosts like ember_cli automatically enable precise shadow-stack root
    // scanning (`CodeGenCtx::use_gc_env`) without requiring `--gc-env`.
    bool uses_gc_heap = false;
};

} // namespace ember
