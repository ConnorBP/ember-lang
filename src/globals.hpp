// ember global initializer evaluation (the load-time gap the v1.0 integration
// found). ember does NOT run script code at load — so a global's `= <expr>`
// initializer is parsed + sema'd but, before this helper, never evaluated into
// the globals block (the block was zero-initialized; a host or @entry had to
// seed globals). This helper evaluates CONST initializers (literals + constexpr-
// foldable exprs: 10, 2.5f, 1+2, -x where x is a literal, etc.) at load and
// writes them into the globals block, so `global g : f32 = 10.0f;` starts at 10.
//
// Non-const initializers (global g = some_fn(); or g = other_global;) are NOT
// evaluable at load (the JIT'd fns don't exist yet, and other globals' values
// aren't known) — those stay zero-initialized (the host or @entry seeds them,
// same as before). Only what try_eval_const_* folds is baked here. Sema has
// already replaced every initializer that names a const (and every other
// foldable one) with a literal, and rejects a const that cannot fold.
//
// Chunk c3: aggregate globals (struct / fixed-array / slice) are folded here
// too. A struct global's StructLit initializer is const-folded field-by-field
// into the typed block at the global's per-global OFFSET (each field written at
// offset + field_offset, where field_offset comes from the StructLayoutTable);
// non-const field initializers stay zero (same rule as a scalar non-const init).
// A fixed-array global's ArrayLit initializer is const-folded element-by-
// element (each at offset + i*elem_size). A slice global's ArrayLit initializer
// folds its elements into a BACKING region (at the slice's recorded backing
// offset within the block); the slice's 16-byte {ptr,len} slot at its primary
// offset is seeded with {ptr = backing_offset (RELATIVE), len = count} — the
// ptr is a 0-based offset within the block so the baked bytes round-trip
// through .em without loader fixup (codegen's global-slice-load adds
// globals_base at runtime). A non-const element/field stays zero (left as-is).
//
// Security audit F47/K2/K6 (this file):
//  - Element strides and field extents use global_value_bytes() - the same
//    layout-aware size the hosts use to size the block (StructLayout::size for
//    a by-value struct, len*elem for a fixed array, 16 for a slice/lambda) -
//    never Type::byte_size(), which is 0 for a struct (the old stride-8
//    fallback overflowed the block for structs < 8 bytes and overlapped
//    elements for structs > 8 bytes).
//  - Every write is bounds-checked against the block (gic.bytes.size());
//    an out-of-range write is skipped, never performed.
//  - A slice EMBEDDED in an aggregate (a struct field, a fixed-array or
//    slice-of-slices element) has no backing region in the block, so its
//    {ptr,len} words are never baked from initializer data (the old code
//    wrote the literal's ELEMENTS into the 16-byte header: `[[4096, 1]]`
//    forged {ptr=4096,len=1}). It stays zero = the empty slice, an ABSOLUTE
//    {null,0}, consistent with K2 (embedded slice words are absolute). Sema
//    rejects such initializers so the gap is never silent.
//
// The host calls this AFTER sema + after sizing the globals block, BEFORE the
// first script call. Idempotent + safe to call even with no globals.
#pragma once
#include "ast.hpp"          // Program, GlobalDecl, Type, Prim, StructLit, ArrayLit
#include "ast_cast.hpp"
#include "sema.hpp"          // try_eval_const_i64/f32/bool, StructLayoutTable
#include "num_convert.hpp"   // float -> int saturation (D4)
#include "typed_containers.hpp"  // tc::is_bounded_name (GA-LANG-14)
#include <cstdint>
#include <cstring>
#include <climits>
#include <vector>
#include <string>
#include <unordered_map>

namespace ember {

// The globals block layout a host uses (mirrors codegen.hpp's GlobalsBlock,
// kept here as a standalone {index, offsets, sizes, backing, types, structs}
// set). `bytes` is the TYPED globals block (zero-initialized by the host);
// this helper writes folded initializer values into it by per-global OFFSET.
// `index` is the legacy flat slot index (kept for backward compat — a host
// that only seeds scalar globals can leave offsets/backing empty and the
// helper falls back to index*8, but typed offsets are required for aggregate
// globals to land at their non-8-byte slots).
struct GlobalInitCtx {
    std::vector<uint8_t>& bytes;                               // the typed globals block
    const std::unordered_map<std::string, uint32_t>& index;    // name -> legacy slot index
    const std::unordered_map<std::string, const Type*>& types; // name -> Type
    // c3 typed layout: per-global byte offset + size + (for slice globals) the
    // backing-region byte offset within the block. When offsets is empty the
    // helper falls back to index*8 (the legacy scalar-only layout).
    const std::unordered_map<std::string, uint32_t>* offsets = nullptr;
    const std::unordered_map<std::string, uint32_t>* sizes = nullptr;
    const std::unordered_map<std::string, uint32_t>* backing_offsets = nullptr; // slice globals only
    const StructLayoutTable* structs = nullptr;
    // Optional host hook to materialize a `string`-typed global's string-literal
    // initializer into an opaque i64 handle at load (the string extension owns
    // the handle store; this helper stays free of that dependency). Receives the
    // literal's raw bytes + length and returns a 1-based handle (0 = null).
    // When null, string-typed globals are left zero (the pre-fix behavior — no
    // host that doesn't wire this regresses).
    int64_t (*string_alloc_fn)(const char* bytes, int64_t len) = nullptr;
};

// K1: bake a function handle / capture-free lambda value exactly as lowering
// materializes it (thin_lower / codegen FnHandleExpr: an intra-module handle
// is the bare slot index; a LambdaExpr value is {slot, env}, env = 0 when it
// captures nothing). Sema
// rejects every other initializer for a handle/lambda position, so a handle
// word in the block is never left as a zero (= forged slot-0) handle.
// Returns true iff the value was written.
inline bool fold_callable_init(const Expr& init, const Type* ty, uint8_t* dst) {
    if (!ty) return false;
    if (ty->is_fn_handle) {
        auto* h = ast_as<const FnHandleExpr*>(&init);
        if (!h) return false;
        // Intra-module handles only: a cross-module handle carries a
        // process-local module id (lowering marks it non-serializable), so
        // sema rejects `&mod::fn` in a global initializer instead.
        if (h->is_cross_module || h->slot < 0) return false;
        uint64_t v = uint64_t(h->slot);
        std::memcpy(dst, &v, 8);
        return true;
    }
    if (ty->is_lambda) {
        auto* le = ast_as<const LambdaExpr*>(&init);
        if (!le || le->slot < 0 || !le->captures.empty()) return false;
        int64_t w[2] = {int64_t(le->slot), 0};
        std::memcpy(dst, w, 16);
        return true;
    }
    return false;
}

// Layout-aware byte size of a value of type `t` in the globals block (mirrors
// the hosts' block sizing and CG::value_bytes). Returns 0 for an unknown /
// unsized type (callers then skip the write).
inline size_t global_value_bytes(const Type* t, const StructLayoutTable* structs, int depth = 0) {
    if (!t || depth > 64) return 0;
    if (t->is_slice || t->is_lambda) return 16;
    if (t->array_len > 0) {
        size_t e = global_value_bytes(t->elem.get(), structs, depth + 1);
        if (e == 0 || e > SIZE_MAX / t->array_len) return 0;
        return e * t->array_len;
    }
    if (!t->struct_name.empty() && t->prim == Prim::Void) {
        if (!structs) return 0;
        auto it = structs->find(t->struct_name);
        return (it == structs->end() || it->second.size <= 0) ? 0 : size_t(it->second.size);
    }
    if (!t->struct_name.empty()) return 8;   // opaque handle
    return t->byte_size();
}
// [off, off+n) lies inside a block of `limit` bytes (overflow-safe).
inline bool global_range_ok(size_t off, size_t n, size_t limit) {
    return off <= limit && n <= limit - off;
}

// K2-INIT-CAST-FOLD / K3-N5: try_eval_const_* have no CastExpr case, so any
// `x as T` in a global initializer (a narrow scalar global, a struct field, a
// fixed-array or slice-backing element) was silently left zero. Fold a cast
// whose operand folds, the way the runtime cast computes it: int -> int
// truncates to the target width and sign- / zero-extends; int <-> float
// converts (float -> int saturates at the target width, numconv).
inline int64_t global_normalize_int(int64_t v, const Type* to) {
    const size_t w = to->byte_size();
    if (w == 0 || w >= 8) return v;
    const unsigned bits = unsigned(w * 8);
    const uint64_t mask = (uint64_t(1) << bits) - 1;
    uint64_t u = uint64_t(v) & mask;
    if (!to->is_uint() && ((u >> (bits - 1)) & 1)) u |= ~mask;
    return int64_t(u);
}
inline bool global_fold_f64(const Expr& e, double& out, int depth = 0);
inline bool global_fold_i64(const Expr& e, int64_t& out, int depth = 0) {
    if (depth > 64) return false;
    if (auto* c = ast_as<const CastExpr*>(&e)) {
        const Type* to = c->to.get();
        if (!to || !to->is_int() || to->is_fn_handle || to->is_lambda || !to->struct_name.empty() ||
            to->is_slice || to->array_len > 0 || !c->operand)
            return false;
        const Type* from = c->operand->ty;
        int64_t v;
        if (from && from->is_float()) {
            double d;
            if (!global_fold_f64(*c->operand, d, depth + 1)) return false;
            // D4: saturating at the TARGET width (NaN -> 0), the same table
            // the interpreter and every backend implement.
            v = numconv::f64_to_int_sat(d, int(to->byte_size() * 8), to->is_uint());
        } else if (from && from->is_bool()) {
            bool b;
            if (!try_eval_const_bool(*c->operand, b)) return false;
            v = b ? 1 : 0;
        } else {
            if (!global_fold_i64(*c->operand, v, depth + 1)) return false;
        }
        // `n as E` with a run-time check is no constant unless the number is a value of E
        if (c->enum_check && !enum_cast_value_ok(c->enum_ranges, v, from && from->prim == Prim::U64, to->prim == Prim::U64)) return false;
        out = global_normalize_int(v, to);
        return true;
    }
    return try_eval_const_i64(e, out);
}
inline bool global_fold_f64(const Expr& e, double& out, int depth) {
    if (depth > 64) return false;
    if (auto* c = ast_as<const CastExpr*>(&e)) {
        const Type* to = c->to.get();
        if (!to || !to->is_float() || !c->operand) return false;
        const Type* from = c->operand->ty;
        double d;
        if (from && from->is_float()) {
            if (!global_fold_f64(*c->operand, d, depth + 1)) return false;
        } else if (from && from->is_int() && !from->is_fn_handle && from->struct_name.empty()) {
            int64_t v;
            if (!global_fold_i64(*c->operand, v, depth + 1)) return false;
            const bool wide_unsigned = from->is_uint() && from->byte_size() >= 8;
            if (to->prim == Prim::F32) {   // one rounding, like the hardware conversion
                out = wide_unsigned ? double(numconv::u64_to_f32(uint64_t(v))) : double(numconv::i64_to_f32(v));
                return true;
            }
            d = wide_unsigned ? numconv::u64_to_f64(uint64_t(v)) : numconv::i64_to_f64(v);
        } else {
            return false;
        }
        out = (to->prim == Prim::F32) ? double(float(d)) : d;
        return true;
    }
    return try_eval_const_f64(e, out);
}
inline bool global_fold_f32(const Expr& e, float& out) {
    if (ast_as<const CastExpr*>(&e)) {
        double d;
        if (!global_fold_f64(e, d)) return false;
        out = float(d);
        return true;
    }
    return try_eval_const_f32(e, out);
}

// GA-SAFE-02 (B-F9): the const globals of a program, keyed by canonical key
// (`Ns::name` / bare `name`), so a global initializer that NAMES a const
// aggregate (`global g: i64[2] = Z;`, `Out { inner: CI }`, `Z[1]`, `S.f`,
// `T[0].f`) can be resolved to the const's folded literal and baked like a
// literal written in place. `ns` is the namespace of the global being
// initialized (an unqualified name resolves `Ns::n` first, then top-level `n`,
// like sema). Only a `const` global resolves: a mutable global's value is not
// known at load. Sema has already folded every leaf of a const aggregate to a
// literal, so the resolved node is a StructLit/ArrayLit/literal tree.
struct GlobalConstRefs {
    std::unordered_map<std::string, const GlobalDecl*> by_key;
    std::string ns;
    explicit GlobalConstRefs(const Program& prog) {
        for (const auto& g : prog.globals)
            if (g.is_const && g.init) by_key.emplace(g.key(), &g);
    }
};

inline const Expr* global_resolve_ref(const Expr* e, const GlobalConstRefs* refs, int depth = 0) {
    if (!e || !refs || depth > 64) return e;
    if (auto* id = ast_as<const Ident*>(e)) {
        if (!refs->ns.empty() && id->name.find("::") == std::string::npos) {
            auto q = refs->by_key.find(refs->ns + "::" + id->name);
            if (q != refs->by_key.end()) return global_resolve_ref(q->second->init.get(), refs, depth + 1);
        }
        auto q = refs->by_key.find(id->name);
        if (q != refs->by_key.end()) return global_resolve_ref(q->second->init.get(), refs, depth + 1);
        return e;
    }
    if (auto* f = ast_as<const FieldExpr*>(e)) {
        const Expr* b = global_resolve_ref(f->base.get(), refs, depth + 1);
        if (auto* sl = ast_as<const StructLit*>(b))
            for (const auto& kv : sl->fields)
                if (kv.first == f->field) return global_resolve_ref(kv.second.get(), refs, depth + 1);
        return e;
    }
    if (auto* ix = ast_as<const IndexExpr*>(e)) {
        const Expr* b = global_resolve_ref(ix->base.get(), refs, depth + 1);
        if (auto* al = ast_as<const ArrayLit*>(b)) {
            int64_t i = 0;
            bool have = false;
            if (ix->index_is_const) { i = ix->index_const_value; have = true; }
            else if (ix->index) have = try_eval_const_i64(*ix->index, i);
            const size_t bound = al->repeat ? size_t(al->repeat) : al->elements.size();
            if (have && i >= 0 && size_t(i) < bound)
                return global_resolve_ref(al->elements[al->repeat ? 0 : size_t(i)].get(), refs, depth + 1);
        }
        return e;
    }
    return e;
}

// Const-fold a single scalar field/element initializer into a byte buffer at
// `dst`. Writes 1/2/4/8 bytes per the type's width; leaves the slot UNCHANGED
// (zero from the host's init) when the expr is non-const (same rule as a
// scalar non-const global init — the JIT'd fn doesn't exist at load). Returns
// true iff a const value was folded + written.
inline bool fold_scalar_init(const Expr& init, const Type* ty, uint8_t* dst) {
    if (!ty) return false;
    // never a slice/lambda/aggregate/handle word: only plain scalars fold here
    if (ty->is_slice || ty->is_lambda || ty->array_len > 0 || !ty->struct_name.empty() ||
        ty->is_fn_handle)
        return false;
    if (ty->is_int()) {
        int64_t v;
        if (global_fold_i64(init, v)) {
            // write the type's width bytes (i8..i64), little-endian, so a u8
            // field of a struct folds into 1 byte not 8.
            size_t w = ty->byte_size();
            if (w == 0) w = 8;
            std::memcpy(dst, &v, w);
            return true;
        }
    } else if (ty->is_float()) {
        // C6: an f64 field/element must bake the FULL double bits, not a
        // float-narrowed value. try_eval_const_f32 casts through float, which
        // loses precision for an f64 literal (0.1 -> 0.10000000149...); that
        // baked value then compares unequal to an equal-precision f64 local
        // (codegen's FloatLit f64 case stores the real double). So for F64 we
        // fold through try_eval_const_f64 (no narrowing) and memcpy the raw
        // double bytes; for F32 we keep the float fold + 4-byte store.
        if (ty->prim == Prim::F64) {
            double v;
            if (global_fold_f64(init, v)) {
                const uint64_t bits = numconv::f64_bits(v);   // a NaN starts with the same bytes on every machine
                std::memcpy(dst, &bits, 8);
                return true;
            }
        } else {
            float v;
            if (global_fold_f32(init, v)) {
                const uint32_t bits = numconv::f32_bits(v);
                std::memcpy(dst, &bits, 4);
                return true;
            }
        }
    } else if (ty->is_bool()) {
        bool v;
        if (try_eval_const_bool(init, v)) {
            int64_t iv = v ? 1 : 0;
            size_t w = ty->byte_size();
            if (w == 0) w = 1;
            std::memcpy(dst, &iv, w);
            return true;
        }
    }
    return false;
}

// Recursively const-fold an aggregate initializer (StructLit / ArrayLit) into
// `base + offset` for a typed global. Struct fields fold at offset +
// field_offset (from the StructLayoutTable); array elements fold at offset +
// i*elem_size. Non-const field/element initializers stay zero (the slot is
// already zero from the host's init — a non-const global init is not evaluable
// at load, the same rule as a scalar non-const init). Recurses into nested
// struct/array field initializers (a struct field that is itself a struct
// literal folds recursively; a struct field that is a fixed-array literal
// folds element-by-element).
// `limit` is the block size; `as_backing` is true only for the top-level
// slice global's backing region (the one place an ArrayLit of a SLICE type
// is laid out element by element).
inline void write_aggregate_init(const Expr& init_in, const Type* ty,
                                 uint8_t* base, size_t offset,
                                 const StructLayoutTable& structs,
                                 size_t limit, bool as_backing = false,
                                 int depth = 0,
                                 const GlobalConstRefs* refs = nullptr) {
    if (!ty || depth > 64) return;
    // B-F9: an initializer that names a const aggregate (or a field / index
    // chain into one) bakes that const's folded value.
    const Expr& init = *global_resolve_ref(&init_in, refs);
    // K2: a slice embedded in an aggregate has no backing storage in the
    // block; its {ptr,len} header is never baked from literal data.
    if (ty->is_slice && !as_backing) return;
    if (auto* sl = ast_as<const StructLit*>(&init)) {
        if (!structs.count(sl->type_name)) return;
        const StructLayout& layout = structs.at(sl->type_name);
        for (auto& kv : sl->fields) {
            auto fit = layout.fields.find(kv.first);
            if (fit == layout.fields.end()) continue;
            const Type* ft = fit->second.ty;
            if (fit->second.offset < 0) continue;
            size_t foff = offset + size_t(fit->second.offset);
            size_t fsz = global_value_bytes(ft, &structs);
            if (fsz == 0 || !global_range_ok(foff, fsz, limit)) continue;
            const Expr* fe = global_resolve_ref(kv.second.get(), refs);
            if (ft && (ft->is_fn_handle || ft->is_lambda)) {
                fold_callable_init(*fe, ft, base + foff);
            } else if (auto* nested_sl = ast_as<const StructLit*>(fe)) {
                // nested struct literal field
                write_aggregate_init(*nested_sl, ft, base, foff, structs, limit, false, depth + 1, refs);
            } else if (auto* nested_al = ast_as<const ArrayLit*>(fe)) {
                // nested array literal field (a fixed-array struct field)
                write_aggregate_init(*nested_al, ft, base, foff, structs, limit, false, depth + 1, refs);
            } else {
                fold_scalar_init(*fe, ft, base + foff);
            }
        }
    } else if (auto* al = ast_as<const ArrayLit*>(&init)) {
        if (!ty->elem) {
            // GA-LANG-14: a bounded list `T[..N]` (no elem; backed by a synthesized {len, items}
            // struct): write len = element count, then bake the elements into `items`.
            if (!tc::is_bounded_name(ty->struct_name)) return;
            auto lit = structs.find(ty->struct_name);
            if (lit == structs.end()) return;
            auto lfit = lit->second.fields.find("len");
            auto ifit = lit->second.fields.find("items");
            if (lfit == lit->second.fields.end() || ifit == lit->second.fields.end() || !ifit->second.ty) return;
            size_t count = al->repeat ? size_t(al->repeat) : al->elements.size();
            if (ifit->second.ty->array_len > 0 && count > ifit->second.ty->array_len) count = ifit->second.ty->array_len;
            const size_t len_off = offset + size_t(lfit->second.offset);
            if (global_range_ok(len_off, 8, limit)) {
                const int64_t n = int64_t(count);
                std::memcpy(base + len_off, &n, 8);
            }
            write_aggregate_init(*al, ifit->second.ty, base, offset + size_t(ifit->second.offset), structs,
                                 limit, false, depth + 1, refs);
            return;
        }
        const Type* elem_ty = ty->elem.get();
        // F47: the real element stride (struct layout size, not byte_size()).
        const size_t elem_sz = global_value_bytes(elem_ty, &structs);
        if (elem_sz == 0) return;
        // Repeat literal `[v; N]`: bake element 0 once, then copy its bytes to 1..N-1.
        size_t count = al->repeat ? size_t(al->repeat) : al->elements.size();
        if (ty->array_len > 0 && count > ty->array_len) count = ty->array_len;
        const size_t bake_n = (al->repeat && count > 0) ? 1 : count;
        for (size_t i = 0; i < bake_n; ++i) {
            if (i > (SIZE_MAX - offset) / elem_sz) return;
            size_t eoff = offset + i * elem_sz;
            if (!global_range_ok(eoff, elem_sz, limit)) return;
            const Expr* ee = global_resolve_ref(al->elements[i].get(), refs);
            if (elem_ty->is_fn_handle || elem_ty->is_lambda) {
                fold_callable_init(*ee, elem_ty, base + eoff);
            } else if (auto* nested_sl = ast_as<const StructLit*>(ee)) {
                write_aggregate_init(*nested_sl, elem_ty, base, eoff, structs, limit, false, depth + 1, refs);
            } else if (auto* nested_al = ast_as<const ArrayLit*>(ee)) {
                write_aggregate_init(*nested_al, elem_ty, base, eoff, structs, limit, false, depth + 1, refs);
            } else {
                fold_scalar_init(*ee, elem_ty, base + eoff);
            }
        }
        if (al->repeat) {
            for (size_t i = 1; i < count; ++i) {
                if (i > (SIZE_MAX - offset) / elem_sz) return;
                const size_t eoff = offset + i * elem_sz;
                if (!global_range_ok(eoff, elem_sz, limit)) return;
                std::memcpy(base + eoff, base + offset, elem_sz);
            }
        }
    }
}

// Evaluate every global's const initializer and write it into `gic.bytes`.
// Returns the count of globals whose initializer was folded + baked. A global
// with no init, or a non-const init, is left as-is (zero from the host's init).
inline size_t eval_global_initializers(const Program& prog, GlobalInitCtx gic) {
    size_t baked = 0;
    GlobalConstRefs refs(prog);
    for (const auto& g : prog.globals) {
        if (!g.init) continue;                       // no initializer -> leave zero
        refs.ns = g.ns;
        // B-F9: `global g: T = CONST_AGG;` / `= CONST_AGG[i].f` bakes the const's value.
        const Expr& init = *global_resolve_ref(g.init.get(), &refs);
        const std::string gk = g.key();              // canonical qualified key (Ns::g / bare g)
        // resolve the per-global byte offset. Typed offsets (c3) for aggregate
        // globals; fall back to the legacy flat index*8 when the host hasn't
        // wired offsets (scalar-only hosts keep working — offset == index*8).
        size_t offset = 0;
        bool have_typed = false;
        if (gic.offsets) {
            auto oit = gic.offsets->find(gk);
            if (oit != gic.offsets->end()) { offset = oit->second; have_typed = true; }
        }
        if (!have_typed) {
            auto iit = gic.index.find(gk);
            if (iit == gic.index.end()) continue;    // host didn't register this global
            offset = size_t(iit->second) * 8;
        }
        const Type* t = nullptr;
        auto tit = gic.types.find(gk);
        if (tit != gic.types.end()) t = tit->second;
        // F47/K6: never write past the block. The global's own extent must
        // fit; aggregate writes are additionally bounds-checked per element.
        const size_t limit = gic.bytes.size();
        {
            size_t gsz = global_value_bytes(t, gic.structs);
            if (gsz == 0) gsz = 8;
            if (!global_range_ok(offset, gsz, limit)) continue;
        }
        uint8_t* slot = gic.bytes.data() + offset;

        if (t && (t->is_fn_handle || t->is_lambda)) {
            // K1: `global g: fn(..) = &f;` / a capture-free lambda literal.
            if (fold_callable_init(init, t, slot)) ++baked;
        } else if (t && (t->is_int())) {
            int64_t v;
            if (global_fold_i64(init, v)) {
                size_t w = t->byte_size(); if (w == 0) w = 8;
                std::memcpy(slot, &v, w);
                ++baked;
            }
        } else if (t && t->is_float()) {
            // C6: preserve full double precision for an f64 global. Folding
            // through try_eval_const_f32 narrows 0.1 to a float first, then
            // promotes back to double — the baked bytes no longer match the
            // real 0.1 double an f64 local holds (codegen stores the full
            // double for an f64 literal), so `g == local` compares unequal.
            // try_eval_const_f64 folds at double precision and memcpys the raw
            // f64 bytes, matching codegen's FloatLit f64 path exactly.
            if (t->prim == Prim::F64) {
                double v;
                if (global_fold_f64(init, v)) {
                    const uint64_t bits = numconv::f64_bits(v);
                    std::memcpy(slot, &bits, 8);
                    ++baked;
                }
            } else {
                float v;
                if (global_fold_f32(init, v)) {
                    const uint32_t bits = numconv::f32_bits(v);
                    std::memcpy(slot, &bits, 4);
                    ++baked;
                }
            }
        } else if (t && t->is_bool()) {
            bool v;
            if (try_eval_const_bool(init, v)) {
                int64_t iv = v ? 1 : 0;
                size_t w = t->byte_size(); if (w == 0) w = 1;
                std::memcpy(slot, &iv, w);
                ++baked;
            }
        } else if (t && t->prim == Prim::I64 && t->struct_name == "string" && gic.string_alloc_fn) {
            // A `string`-typed global (opaque i64 handle into the string
            // extension's host store). Only a bare string-literal initializer is
            // materializable at load — the literal's bytes go straight to the
            // host hook, which returns the handle; we bake that handle (8 bytes)
            // into the global slot so the first script read sees a live string.
            // (Globals with non-literal string initializers, e.g. `global g =
            //  make_str();`, stay zero — the JIT'd fn doesn't exist at load, same
            // as the int/float/bool non-const case above.)
            if (auto* lit = ast_as<const StringLit*>(&init)) {
                int64_t h = gic.string_alloc_fn(lit->s.c_str(), int64_t(lit->s.size()));
                std::memcpy(slot, &h, 8);
                ++baked;
            }
        } else if (t && (t->is_slice || t->array_len > 0 ||
                         (gic.structs && !t->struct_name.empty() && gic.structs->count(t->struct_name)))) {
            // Aggregate global initializer (chunk c3): fold a StructLit /
            // ArrayLit into the typed block. A struct global folds its fields
            // at offset + field_offset; a fixed-array global folds its elements
            // at offset + i*elem_size. A slice global folds its elements into
            // a BACKING region (at the slice's recorded backing offset) and
            // seeds its 16-byte {ptr,len} slot with {ptr = backing_offset
            // (RELATIVE within the block), len = count} — codegen's global-
            // slice-load adds globals_base at runtime, so the baked bytes
            // round-trip through .em without loader fixup. A non-const field/
            // element initializer stays zero (same rule as a scalar non-const).
            if (gic.structs) {
                if (t->is_slice && gic.backing_offsets) {
                    // slice global: fold the backing elements into the backing
                    // region, then seed {ptr = backing_offset (RELATIVE), len}.
                    auto bit = gic.backing_offsets->find(gk);
                    if (bit != gic.backing_offsets->end()) {
                        size_t back_off = bit->second;
                        // only ever sees slice ArrayLits; repeat literals need a fixed-array type
                        if (auto* al = ast_as<const ArrayLit*>(&init)) {
                            const size_t esz = global_value_bytes(t->elem.get(), gic.structs);
                            const size_t n = al->elements.size();
                            // the whole backing region must lie in the block
                            if (esz == 0 || n > SIZE_MAX / esz ||
                                !global_range_ok(back_off, n * esz, limit))
                                continue;
                            write_aggregate_init(*al, t, gic.bytes.data(), back_off, *gic.structs,
                                                 limit, /*as_backing=*/true, 0, &refs);
                            // seed the {ptr,len} slot: ptr = backing_off (relative),
                            // len = element count.
                            uint64_t rel_ptr = back_off;
                            uint64_t len = uint64_t(al->elements.size());
                            std::memcpy(slot, &rel_ptr, 8);
                            std::memcpy(slot + 8, &len, 8);
                            ++baked;
                        }
                    }
                } else {
                    // struct or fixed-array global: fold directly into the
                    // slot at its offset.
                    write_aggregate_init(init, t, gic.bytes.data(), offset, *gic.structs, limit,
                                         false, 0, &refs);
                    ++baked;
                }
            }
        }
        // else: an aggregate global without a structs table, or an unknown
        // shape — left zero (the host owns that state via natives today).
    }
    return baked;
}

} // namespace ember
