// GA-LANG-14 / GA-LANG-16 helpers: header-only AST builders and predicates used by
// sema's compiler-generated desugars (repeat array literals today, bounded lists
// in later steps). Every generated node carries the loc of the user expression it
// comes from, and compiler temps are named `__tc$<tag><K>` (`$` is not lexable, so
// a user identifier can never collide).
#pragma once
#include "ast.hpp"
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>

namespace ember::tc {

// A bounded list type `T[..N]` is a named-struct Type whose struct_name is the canonical
// spelling `<elem>[..N]` (see parser parse_type). No user struct name can contain `[..`.
inline bool is_bounded_name(const std::string& n) {
    return n.size() >= 6 && n.back() == ']' && n.find("[..") != std::string::npos;
}
inline bool is_bounded(const Type* t) {
    return t && !t->is_gc_ref && !t->is_slice && t->array_len == 0 && t->prim == Prim::Void &&
           is_bounded_name(t->struct_name);
}

inline std::string temp_name(const char* tag, int n) {
    return std::string("__tc$") + tag + std::to_string(n);
}

inline ExprPtr ident(const std::string& name, Loc l) {
    auto e = std::make_unique<Ident>(); e->loc = l; e->name = name; return e;
}
inline ExprPtr int_lit(int64_t v, Loc l) {
    auto e = std::make_unique<IntLit>(); e->loc = l; e->v = v; return e;
}
inline ExprPtr field(ExprPtr base, const std::string& name, Loc l) {
    auto e = std::make_unique<FieldExpr>(); e->loc = l; e->base = std::move(base); e->field = name; return e;
}
// Compiler-generated access to a bounded list's synthesized `len` / `items` field.
inline ExprPtr internal_field(ExprPtr base, const std::string& name, Loc l) {
    auto e = std::make_unique<FieldExpr>(); e->loc = l; e->base = std::move(base); e->field = name;
    e->tc_internal = true; return e;
}
inline ExprPtr index(ExprPtr base, ExprPtr idx, Loc l) {
    auto e = std::make_unique<IndexExpr>(); e->loc = l; e->base = std::move(base); e->index = std::move(idx); return e;
}
inline ExprPtr binary(BinExpr::Op op, ExprPtr a, ExprPtr b, Loc l) {
    auto e = std::make_unique<BinExpr>(); e->loc = l; e->op = op; e->lhs = std::move(a); e->rhs = std::move(b); return e;
}
inline ExprPtr cast(ExprPtr v, std::shared_ptr<Type> to, Loc l) {
    auto e = std::make_unique<CastExpr>(); e->loc = l; e->operand = std::move(v); e->to = std::move(to); return e;
}
// `target = value` (or `target op= value` when compound is set).
inline ExprPtr assign(ExprPtr target, ExprPtr value, Loc l, bool init_store,
                      std::optional<BinExpr::Op> compound = std::nullopt) {
    auto e = std::make_unique<AssignExpr>(); e->loc = l; e->target = std::move(target);
    e->value = std::move(value); e->compound = compound; e->tc_init_store = init_store; return e;
}
inline std::unique_ptr<LetStmt> let(const std::string& name, std::shared_ptr<Type> ty, ExprPtr init,
                                    bool is_mut, Loc l) {
    auto s = std::make_unique<LetStmt>();
    s->loc = l; s->name = name; s->ty = std::move(ty); s->init = std::move(init);
    s->is_auto = (s->ty == nullptr); s->is_const = !is_mut; s->const_kw = false;
    return s;
}
inline StmtPtr expr_stmt(ExprPtr e, Loc l) {
    auto s = std::make_unique<ExprStmt>(); s->loc = l; s->expr = std::move(e); return s;
}
inline StmtPtr for_stmt(std::unique_ptr<LetStmt> init, ExprPtr cond, ExprPtr step, Block body, Loc l) {
    auto s = std::make_unique<ForStmt>(); s->loc = l; s->init = std::move(init);
    s->cond = std::move(cond); s->step = std::move(step); s->body = std::move(body); return s;
}
inline StmtPtr while_stmt(ExprPtr cond, Block body, Loc l) {
    auto s = std::make_unique<WhileStmt>(); s->loc = l; s->cond = std::move(cond); s->body = std::move(body); return s;
}

// True ONLY when the literal `v` is the all-zero bit pattern of `elem`, so a
// zero-filled (no-initializer) binding already equals `[v; N]`: IntLit 0 with a
// plain integer element (not a typed enum, handle or pointer), FloatLit +0.0 with
// an f32/f64 element, BoolLit false with a bool element. Structs and enums: false.
inline bool zero_literal_matches(const Expr& v, const Type& elem) {
    if (!elem.struct_name.empty() || elem.is_slice || elem.array_len > 0 || elem.is_lambda ||
        elem.is_fn_handle || elem.is_gc_ref || !elem.enum_name.empty()) return false;
    if (auto* il = dynamic_cast<const IntLit*>(&v)) return il->v == 0 && elem.is_int();
    if (auto* fl = dynamic_cast<const FloatLit*>(&v)) {
        if (!elem.is_float()) return false;
        uint64_t bits = 0; std::memcpy(&bits, &fl->v, sizeof bits);
        return bits == 0;
    }
    if (auto* bl = dynamic_cast<const BoolLit*>(&v)) return !bl->v && elem.is_bool();
    return false;
}

}  // namespace ember::tc
