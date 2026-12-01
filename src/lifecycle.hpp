// ember lifecycle host-discovery API (docs/LIFECYCLE.md §1-§2).
//
// Annotation-based discovery: the host queries a compiled module's annotated
// functions and drives them. @entry runs once at load; @on_tick runs per frame
// (host-controlled loop); @event("name") runs when the host dispatches that
// event. This is the static v1 model — no script-side function references
// (those are ROADMAP Tier 2), no dynamic registration. The host resolves a
// name to a slot (docs/HOT_RELOAD.md §7: caching the slot is safe, indices never
// change) and calls it via the dispatch table.
//
// Pure introspection over Program::funcs[].annotations — no JIT change.
//
// HOST CONTRACT (K5): the host calls script functions through FIXED-SHAPE
// thunks (ember_call_void(entry, ctx), ember_call_i64(entry, ctx, a), ...).
// A thunk leaves its own arguments in the parameter registers (entry address,
// context_t*, the previous pipe value), so a script function whose declared
// parameters do not EXACTLY match the thunk binds those host values as its
// parameters — e.g. a slice parameter becomes {ptr = &context_t, len = huge},
// a bounds-checked view over host memory. A host MUST therefore check the
// declared signature with host_signature_ok() (below) before EVERY call through
// a fixed thunk; discovery (get_annotated_functions) does not filter.
//
// This header also carries the shared, overflow-checked host globals-block
// layout (K6, compute_host_globals_layout) so every host sizes the block from
// the real typed layout instead of a wrapped uint32 or `globals * 8`.
#pragma once
#include "ast.hpp"        // Program, FuncDecl, Annotation, Type, GlobalDecl, ArrayLit
#include "sema.hpp"       // StructLayoutTable
#include "globals.hpp"    // global_value_bytes (the initializer's sizing rule, TC6)
#include "context.hpp"    // DEFAULT_MAX_CALL_DEPTH (host_stack_depth_limit)
#include "safety.hpp"     // safety::stack_headroom_bytes (host_stack_depth_limit)
#include "thin_ir.hpp"    // THIN_MAX_FRAME_BYTES (kHostScriptFrameBoundBytes)
#include <climits>
#include <cstdint>
#include <string>
#include <vector>
#include <unordered_map>
#include <cstdint>
#include <cstddef>

namespace ember {

// A discovered annotated function: its name, dispatch slot (stable across
// reloads — docs/HOT_RELOAD.md §4), and signature (the host passes args per the
// signature, docs/LIFECYCLE.md §2). The host caches the slot and calls per frame.
struct AnnotatedFn {
    std::string name;
    int slot = -1;
    Type ret;
    std::vector<Type> params;
    std::vector<std::string> annotation_args;  // e.g. @event("player_hit") -> {"player_hit"}
    // Compiler-generated bodies are never host entries (K5): a lambda body's
    // params[0] is the hidden __env pointer, and a coroutine body (sema sets
    // is_coroutine when it sees `yield`) is entered through coroutine_start /
    // next, never called directly. Carried here so host_signature_ok can
    // refuse them without the FuncDecl.
    bool is_lambda = false;
    bool is_coroutine = false;
};

// Query every function annotated `annotation` (e.g. "@on_tick", "@entry").
// Returns one AnnotatedFn per matching function. Empty if none.
// `annotation` is matched with or without a leading '@' (both "@on_tick" and
// "on_tick" work — the parser stores annotation names without '@').
inline std::vector<AnnotatedFn> get_annotated_functions(const Program& prog,
                                                        const std::string& annotation) {
    std::string want = annotation;
    if (!want.empty() && want[0] == '@') want = want.substr(1);  // strip leading @
    std::vector<AnnotatedFn> out;
    for (const auto& fn : prog.funcs) {
        for (const auto& ann : fn.annotations) {
            if (ann.name == want) {
                AnnotatedFn af;
                af.name = fn.name;
                af.slot = fn.slot;
                af.ret = fn.ret ? *fn.ret : Type{};
                for (const auto& p : fn.params) af.params.push_back(p.ty ? *p.ty : Type{});
                af.annotation_args = ann.args;
                af.is_lambda = fn.is_lambda;
                af.is_coroutine = fn.is_coroutine;
                out.push_back(std::move(af));
                break;  // a function annotated the same name twice is a sema error; first match
            }
        }
    }
    return out;
}

// Query @event("name") functions — annotation "event" whose first arg matches
// `event_name`. This is the event-dispatch helper: the host fires event "X"
// and calls every @event("X") function. Empty if none match.
inline std::vector<AnnotatedFn> get_event_handlers(const Program& prog,
                                                    const std::string& event_name) {
    auto all = get_annotated_functions(prog, "event");
    std::vector<AnnotatedFn> out;
    for (auto& af : all) {
        if (!af.annotation_args.empty() && af.annotation_args[0] == event_name)
            out.push_back(std::move(af));
    }
    return out;
}

// The @entry function, if any (docs/LIFECYCLE.md §1). Returns nullptr if the module
// has no @entry. A module should have at most one (sema could enforce; the
// host takes the first if multiple, matching "spec does not reserve a name").
inline const AnnotatedFn* get_entry_function(const Program& prog) {
    static thread_local AnnotatedFn cached;
    auto v = get_annotated_functions(prog, "entry");
    if (v.empty()) return nullptr;
    cached = std::move(v[0]);
    return &cached;
}

// ─── K5: host-call signature checks ───────────────────────────────────────
//
// The thunk shapes a host may call a script function through:
//   Void      ember_call_void(entry, ctx)            fn() -> void|int|bool
//             (main/--fn, @entry, @on_tick, @event, --load-em, bundles)
//   I64Arg    ember_call_i64(entry, ctx, a)          fn(i64|u64) -> void|int|bool
//             (dynamic lifecycle routines: register_routine(fn, data))
//   PipeStage ember_call_i64(entry, ctx, a)          fn(i64|u64) -> int
//             (`ember pipe` stages: the result feeds the next stage)
//   I64I64    ember_call_i64_i64(entry, ctx, a, b)   fn(i64|u64, i64|u64) -> void|int|bool
//
// Rules: a parameter must be a full-width plain integer (i64/u64) — never a
// slice/array/struct/string/lambda/fn handle/float/narrow int/typed enum. A
// return must come back in the GP return register as a plain value: void,
// bool or an integer (a typed enum is an integer here). Struct/array returns
// (hidden result pointer), slice/lambda returns (two words), fn-handle returns
// and float returns (v0/xmm0, never read by the thunk) are rejected.
enum class HostThunk { Void, I64Arg, PipeStage, I64I64 };

inline bool host_type_is_handle_like(const Type& t) {
    return t.is_fn_handle || t.is_cross_module_handle || t.is_lambda;
}

// A full-width plain integer parameter (what the thunk passes in x0/rcx...).
inline bool host_param_ok(const Type& t) {
    if (host_type_is_handle_like(t) || t.is_slice || t.array_len != 0 ||
        !t.struct_name.empty() || !t.enum_name.empty())
        return false;
    return t.prim == Prim::I64 || t.prim == Prim::U64;
}

// A GP-register scalar return (or void). `require_int` excludes void/bool
// (pipe stages feed their result to the next stage as an i64).
inline bool host_return_ok(const Type& t, bool require_int) {
    if (host_type_is_handle_like(t) || t.is_slice || t.array_len != 0 ||
        !t.struct_name.empty())
        return false;
    if (t.prim == Prim::Void) return !require_int;
    if (t.prim == Prim::Bool) return !require_int;
    return t.is_int();   // i8..u64 (typed enums are integers)
}

inline const char* host_thunk_shape(HostThunk k) {
    switch (k) {
    case HostThunk::Void:      return "fn() -> void|int|bool";
    case HostThunk::I64Arg:    return "fn(i64) -> void|int|bool";
    case HostThunk::PipeStage: return "fn(i64) -> i64";
    case HostThunk::I64I64:    return "fn(i64, i64) -> void|int|bool";
    }
    return "?";
}

// true iff (params, ret) can be called through thunk `k`. On false, *why
// (optional) receives a one-line reason naming the required shape.
inline bool host_signature_ok(const std::vector<Type>& params, const Type& ret,
                              HostThunk k, std::string* why = nullptr) {
    size_t want = (k == HostThunk::Void) ? 0u : (k == HostThunk::I64I64 ? 2u : 1u);
    auto fail = [&](const std::string& m) {
        if (why) *why = m + " (a host-called function must be " + host_thunk_shape(k) + ")";
        return false;
    };
    if (params.size() != want)
        return fail("takes " + std::to_string(params.size()) + " parameter(s), expected " +
                    std::to_string(want));
    for (size_t i = 0; i < params.size(); ++i)
        if (!host_param_ok(params[i]))
            return fail("parameter " + std::to_string(i + 1) + " has type '" +
                        params[i].to_string() + "'");
    if (!host_return_ok(ret, k == HostThunk::PipeStage))
        return fail("return type '" + ret.to_string() + "' is not returned in the GP register");
    return true;
}

// A compiler-generated body is never callable through a host thunk, whatever
// its signature looks like: sema prepends a hidden `__env: i64` parameter to a
// lambda body (so a zero-parameter lambda looks like fn(i64) -> T and a pipe
// stage / routine value would become its env pointer), and a coroutine body is
// only entered through coroutine_start/next. Mirrors engine.cpp's
// entry_shape_of. Call AFTER sema (is_coroutine and the __env parameter are
// set by sema).
inline bool host_generated_body_ok(bool is_lambda, bool is_coroutine, HostThunk k,
                                   std::string* why) {
    if (!is_lambda && !is_coroutine) return true;
    if (why)
        *why = std::string(is_lambda ? "it is a compiler-generated lambda body"
                                     : "it is a coroutine body (it yields; start it with "
                                       "coroutine_start)") +
               " (a host-called function must be " + host_thunk_shape(k) + ")";
    return false;
}

inline bool host_signature_ok(const FuncDecl& fn, HostThunk k, std::string* why = nullptr) {
    if (!host_generated_body_ok(fn.is_lambda, fn.is_coroutine, k, why)) return false;
    std::vector<Type> ps;
    ps.reserve(fn.params.size());
    for (const auto& p : fn.params) ps.push_back(p.ty ? *p.ty : Type{});
    return host_signature_ok(ps, fn.ret ? *fn.ret : Type{}, k, why);
}

inline bool host_signature_ok(const AnnotatedFn& af, HostThunk k, std::string* why = nullptr) {
    if (!host_generated_body_ok(af.is_lambda, af.is_coroutine, k, why)) return false;
    return host_signature_ok(af.params, af.ret, k, why);
}

// The FuncDecl that owns dispatch slot `slot` (the function a host actually
// calls), or nullptr. Hosts resolve the decl BY SLOT — never by bare name,
// which can name a different (e.g. namespaced) function than the slot.
inline const FuncDecl* find_func_by_slot(const Program& prog, int slot) {
    if (slot < 0) return nullptr;
    for (const auto& fn : prog.funcs)
        if (fn.slot == slot) return &fn;
    return nullptr;
}

// Qualified script-slot assignment shared by hosts: a top-level fn is keyed by
// its name, a namespaced fn ONLY by `Ns::name` (so `foo` and `Ns::foo` never
// share a key and a bare call can never be dispatched to the namespaced fn).
// Assigns fn.slot densely in declaration order and returns the slot map.
inline std::unordered_map<std::string, int> assign_script_slots(Program& prog) {
    std::unordered_map<std::string, int> slots;
    int si = 0;
    for (auto& fn : prog.funcs) {
        slots[fn.ns.empty() ? fn.name : fn.ns + "::" + fn.name] = si;
        fn.slot = si++;
    }
    return slots;
}

// ─── K6: checked host globals-block layout ────────────────────────────────
//
// Scalars occupy their natural width at an 8-aligned offset; structs their
// StructLayout::size; fixed arrays elem*len; slices and lambdas 16 bytes.
// Slice globals with an ArrayLit initializer get a backing region appended
// after all primary slots. All arithmetic is uint64 with overflow checks; the
// block is capped at HOST_MAX_GLOBALS_BYTES (== em_file.hpp MAX_GLOBALS, the
// same 64 MiB budget sema and the .em loader enforce) so every offset fits the
// uint32 GlobalsBlock maps and the int32 displacements the backends bake.
// The layout is byte-for-byte the one the hosts computed before for every
// program that fits; an oversized/wrapping program is now rejected instead of
// silently getting an undersized block.
constexpr uint64_t HOST_MAX_GLOBALS_BYTES = 64ull * 1024ull * 1024ull;

struct HostGlobalsLayout {
    uint64_t total_size = 0;
    std::unordered_map<std::string, uint32_t> offsets;
    std::unordered_map<std::string, uint32_t> sizes;
    std::unordered_map<std::string, uint32_t> backing_offsets;  // slice globals only
};

// Checked byte width of a value of type `t` in the globals block. Returns
// false on overflow, excessive nesting, or a width above `cap`.
inline bool host_value_bytes_checked(const Type* t, const StructLayoutTable* structs,
                                     uint64_t cap, uint64_t& out, int depth = 0) {
    if (depth > 64) return false;
    if (!t) { out = 8; return true; }
    if (t->is_slice || t->is_lambda) { out = 16; return true; }
    if (t->array_len > 0) {
        uint64_t e = 0;
        if (!host_value_bytes_checked(t->elem.get(), structs, cap, e, depth + 1)) return false;
        const uint64_t n = t->array_len;
        if (e != 0 && n > cap / e) return false;   // e*n > cap (and no u64 wrap)
        out = e * n;
        return true;
    }
    if (!t->struct_name.empty() && structs) {
        auto it = structs->find(t->struct_name);
        if (it != structs->end()) {
            if (it->second.size < 0) return false;
            out = uint64_t(it->second.size);
            return out <= cap;
        }
    }
    switch (t->prim) {
    case Prim::Bool: case Prim::I8: case Prim::U8: out = 1; return true;
    case Prim::I16: case Prim::U16: out = 2; return true;
    case Prim::I32: case Prim::U32: case Prim::F32: out = 4; return true;
    default: out = 8; return true;
    }
}

// Compute the typed globals layout. Returns false + *err (if non-null) when a
// single global or the whole block (primary slots + slice backings) exceeds
// `cap` bytes; `out` is then unspecified and the host must not allocate.
inline bool compute_host_globals_layout(const Program& prog, const StructLayoutTable& structs,
                                        HostGlobalsLayout& out, std::string* err = nullptr,
                                        uint64_t cap = HOST_MAX_GLOBALS_BYTES) {
    out = HostGlobalsLayout{};
    auto fail = [&](const std::string& name, const char* what) {
        if (err) *err = "global '" + name + "': " + what + " (the globals block is capped at " +
                        std::to_string(cap) + " bytes)";
        return false;
    };
    auto align8 = [](uint64_t v) -> uint64_t { return (v + 7u) & ~uint64_t(7); };
    uint64_t cur = 0;
    // Pass 1: primary slots (scalar/struct/fixed-array/slice {ptr,len}).
    for (const auto& g : prog.globals) {
        uint64_t sz = 0;
        if (!host_value_bytes_checked(g.ty.get(), &structs, cap, sz))
            return fail(g.name, "type is too large");
        // TC6/K6: a slot is never smaller than the extent globals.hpp's
        // initializer writes for it (global_value_bytes, the rule its
        // per-global bounds checks use), so an initializer can never spill
        // into the next global. The host rule already dominates it for every
        // type today; this keeps the two from drifting apart.
        {
            const size_t gv = global_value_bytes(g.ty.get(), &structs);
            if (uint64_t(gv) > sz) sz = uint64_t(gv);
        }
        cur = align8(cur);
        if (sz > cap || cur > cap - sz) return fail(g.name, "globals block too large");
        // The layout (and globals.hpp's initializer, and every host's
        // GlobalsBlock) is keyed by the BARE name, so two globals sharing a
        // bare name (`x` and `Ns::x`) would collapse onto one slot: typed and
        // bounds-checked as one, placed at the other's offset (out-of-block
        // reads/writes). sema rejects this; fail closed here too, before
        // anything is allocated, so no host depends on that alone.
        if (out.offsets.count(g.name))
            return fail(g.ns.empty() ? g.name : g.ns + "::" + g.name,
                        "is declared more than once (a namespaced global shares a bare "
                        "name with another global)");
        out.offsets[g.name] = uint32_t(cur);
        out.sizes[g.name] = uint32_t(sz);
        cur += sz;
    }
    // Pass 2: backing regions for slice globals with an ArrayLit initializer
    // (a slice global with no initializer stays {0,0} and needs no backing).
    for (const auto& g : prog.globals) {
        if (!g.ty || !g.ty->is_slice || !g.init) continue;
        auto* al = dynamic_cast<const ArrayLit*>(g.init.get());
        if (!al) continue;
        uint64_t elem_sz = 0;
        if (!host_value_bytes_checked(g.ty->elem.get(), &structs, cap, elem_sz))
            return fail(g.name, "slice element type is too large");
        {   // TC6: the initializer folds the backing at global_value_bytes(elem) strides
            const size_t gv = global_value_bytes(g.ty->elem.get(), &structs);
            if (uint64_t(gv) > elem_sz) elem_sz = uint64_t(gv);
        }
        if (elem_sz == 0) elem_sz = 8;
        const uint64_t count = al->elements.size();
        if (count > cap / elem_sz) return fail(g.name, "slice initializer too large");
        const uint64_t bytes = count * elem_sz;
        cur = align8(cur);
        if (cur > cap - bytes) return fail(g.name, "globals block too large");
        out.backing_offsets[g.name] = uint32_t(cur);
        cur += bytes;
    }
    out.total_size = cur;
    return true;
}

// Register every global of `prog` in a host GlobalsBlock (`Block` is
// ember::GlobalsBlock or anything with the same index/types/offsets/sizes
// maps) from a layout computed by compute_host_globals_layout. Each global is
// registered under its bare name and, when namespaced, ALSO under `Ns::name`
// (sema resolves both spellings to the same declaration). A key is never
// overwritten: a collision (two globals with one bare name, or a layout that
// lacks a global) fails with *err instead of silently aliasing two globals
// onto one slot. Shared by every host so none hand-copies this loop.
template <class Block>
inline bool register_host_globals(const Program& prog, const HostGlobalsLayout& layout,
                                  Block& gb, std::string* err = nullptr) {
    uint32_t gi = 0;
    for (const auto& g : prog.globals) {
        const std::string qn = g.ns.empty() ? g.name : g.ns + "::" + g.name;
        const auto oit = layout.offsets.find(g.name);
        const auto sit = layout.sizes.find(g.name);
        if (oit == layout.offsets.end() || sit == layout.sizes.end()) {
            if (err) *err = "global '" + qn + "' has no slot in the globals layout";
            return false;
        }
        const uint32_t idx = gi++;
        auto put = [&](const std::string& key) {
            if (gb.index.count(key) || gb.offsets.count(key) || gb.types.count(key) ||
                gb.sizes.count(key)) {
                if (err) *err = "global '" + qn + "': name '" + key + "' is already registered";
                return false;
            }
            gb.index[key] = idx;
            gb.types[key] = g.ty.get();
            gb.offsets[key] = oit->second;
            gb.sizes[key] = sit->second;
            return true;
        };
        if (!put(g.name)) return false;
        if (!g.ns.empty() && !put(qn)) return false;
    }
    return true;
}

// ─── Script call stacks vs context_t::max_call_depth (FX17 / RC54) ─────────
//
// The only runtime guard against script recursion is the call-depth counter
// (context_t::max_call_depth). Every backend caps one function's frame at
// THIN_MAX_FRAME_BYTES, so the native stack a script call runs on must hold
// max_call_depth such frames (plus call overhead and room for natives), or
// deep recursion overruns the stack (SIGSEGV / access violation in the HOST)
// before the StackOverflow depth trap fires. A process main thread (8 MiB on
// macOS/Linux, 1 MiB on Windows) holds only ~60 / ~5 worst-case frames, far
// below DEFAULT_MAX_CALL_DEPTH (512). EMBEDDER REQUIREMENT
// (docs/spec/SAFETY_AND_SANDBOX.md §4): either run script calls on a thread
// whose stack is at least host_script_stack_bytes(max_call_depth), or set
// max_call_depth to host_stack_depth_limit() on the thread that makes the
// call (it reads that thread's real remaining stack).
inline constexpr size_t kHostScriptFrameBoundBytes =
    size_t(THIN_MAX_FRAME_BYTES) + (size_t(4) << 10);   // frame + call overhead
inline constexpr size_t kHostNativeReserveBytes = size_t(256) << 10;   // natives, trap path

// A stack that holds `depth` worst-case script frames plus 16 MiB for the
// host's own frames, natives and the frontend's recursion (reserve it lazily
// committed: pthread_attr_setstacksize / CreateThread's reservation).
inline constexpr size_t host_script_stack_bytes(int32_t depth) {
    return size_t(depth > 0 ? depth : 0) * kHostScriptFrameBoundBytes + (size_t(16) << 20);
}

// The largest call depth (<= want) the CURRENT thread's remaining stack can
// hold at the worst-case frame size, keeping kHostNativeReserveBytes for
// natives. Never below 2, so the entry frame itself can always run. When the
// thread's stack bounds are unknown (a coroutine / private stack, or a
// platform without a bounds query) `want` is returned unchanged.
inline int32_t host_stack_depth_limit(int32_t want = DEFAULT_MAX_CALL_DEPTH) {
    const size_t head = safety::stack_headroom_bytes();
    if (head == SIZE_MAX) return want;
    size_t frames = head > kHostNativeReserveBytes
                        ? (head - kHostNativeReserveBytes) / kHostScriptFrameBoundBytes : 0;
    if (frames < 2) frames = 2;
    return frames < size_t(want) ? int32_t(frames) : want;
}

} // namespace ember
