// GA-LANG-14 / GA-LANG-16 helpers: header-only AST builders and predicates used by
// sema's compiler-generated desugars (repeat array literals today, bounded lists
// in later steps). Every generated node carries the loc of the user expression it
// comes from, and compiler temps are named `__tc$<tag><K>` (`$` is not lexable, so
// a user identifier can never collide).
#pragma once
#include "ast.hpp"
#include "ast_cast.hpp"
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace ember::tc {

// A bounded list type `T[..N]` is a named-struct Type whose struct_name is the canonical
// spelling `<elem>[..N]` (see parser parse_type). No user struct name can contain `[..`.
// A map `map[K]V` is a synthesized struct named `map[<key>]<value>` (the same shape as a growable list, with two slices in its core:
// `k` and `v`). No user struct name can start with `map[`; the value type may itself end in `[..N]` or `[..]`, so the map names are told
// apart FIRST by every predicate below.
inline bool is_map_name(const std::string& n) {
    return n.size() >= 7 && n.compare(0, 4, "map[") == 0 && n.find('$') == std::string::npos;
}
inline bool is_bounded_name(const std::string& n) {
    if (is_map_name(n)) return false;
    if (n.size() < 6 || n.back() != ']') return false;
    const size_t p = n.rfind("[..");
    if (p == std::string::npos || p + 4 >= n.size()) return false;   // `[..]` (a growable list) has no digits
    for (size_t i = p + 3; i + 1 < n.size(); ++i)
        if (n[i] < '0' || n[i] > '9') return false;
    return true;
}
// A growable list `T[..]` is a synthesized struct named `<elem>[..]`; its one field `s` is a one-element
// array of the core struct `<elem>[..]$c` that holds the {ptr, len} pair (names no user can write).
inline bool is_growable_name(const std::string& n) {
    if (is_map_name(n)) return true;   // a map is a place of the same kind as a list: a fixed spot with memory owned by the module's store
    return n.size() >= 5 && n.compare(n.size() - 4, 4, "[..]") == 0 && n.find('$') == std::string::npos;
}
// A growable PLACE: a list `T[..]` or a map `map[K]V`.
inline bool is_growable(const Type* t) {
    return t && !t->is_gc_ref && !t->is_slice && t->array_len == 0 && t->prim == Prim::Void &&
           is_growable_name(t->struct_name);
}
inline bool is_map(const Type* t) { return is_growable(t) && is_map_name(t->struct_name); }
// A map whose values are texts, `map[K]string`: the value type is spelled after the first `]` (a key type has no brackets). An entry
// of it takes a COPY of the text it is given, so a store into it keeps nothing of the value's memory. A parameter `m: map[K]string`
// is a reference to such a map: the one-element slice of its core struct `map[K]string$c`, marked list_ref.
inline bool is_text_value_map_name(const std::string& n) {
    if (!is_map_name(n)) return false;
    const size_t p = n.find(']');
    return p != std::string::npos && n.compare(p + 1, std::string::npos, "string") == 0;
}
inline bool is_text_value_map(const Type* t) {
    if (!t) return false;
    if (t->is_slice && t->list_ref && t->elem) {
        const std::string& c = t->elem->struct_name;
        return c.size() > 2 && c.compare(c.size() - 2, 2, "$c") == 0 && is_text_value_map_name(c.substr(0, c.size() - 2));
    }
    return is_map(t) && is_text_value_map_name(t->struct_name);
}
inline bool is_list(const Type* t) { return is_growable(t) && !is_map_name(t->struct_name); }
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
inline ExprPtr call(const std::string& name, std::vector<ExprPtr> args, Loc l) {
    auto e = std::make_unique<CallExpr>(); e->loc = l; e->name = name; e->args = std::move(args); return e;
}
// `base[..]` with no bounds.
inline ExprPtr view(ExprPtr base, Loc l) {
    auto e = std::make_unique<ViewExpr>(); e->loc = l; e->base = std::move(base); return e;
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
    if (auto* il = ast_as<const IntLit*>(&v)) return il->v == 0 && elem.is_int();
    if (auto* fl = ast_as<const FloatLit*>(&v)) {
        if (!elem.is_float()) return false;
        uint64_t bits = 0; std::memcpy(&bits, &fl->v, sizeof bits);
        return bits == 0;
    }
    if (auto* bl = ast_as<const BoolLit*>(&v)) return !bl->v && elem.is_bool();
    return false;
}

// ---- pure paths (GA-LANG-14 step 3) ------------------------------------------------------
// A pure path is a chain of Ident / FieldExpr / IndexExpr / DerefExpr whose index sub-expressions
// contain only side-effect-free syntax. Evaluating it twice is observably the same as once, so sema may
// clone it (`len` of a list next to the list itself) without changing meaning.
// An index inside an index inside an index ...: sema re-reads a pure path next to itself (a list and its length), so a path whose index holds
// another such path is copied about twice per level. Past this many levels the path is not pure and the cart must compute the inner index
// into a local first (the message of an impure list access says so). Honest code nests two or three levels.
inline constexpr int kMaxPureIndexNest = 6;
inline bool is_pure_index_expr(const Expr& e, int nest = 0) {
    if (ast_as<const Ident*>(&e) || ast_as<const IntLit*>(&e) || ast_as<const BoolLit*>(&e))
        return true;
    if (auto* f = ast_as<const FieldExpr*>(&e)) return f->base && is_pure_index_expr(*f->base, nest);
    if (auto* i = ast_as<const IndexExpr*>(&e))
        return nest < kMaxPureIndexNest && i->base && i->index && is_pure_index_expr(*i->base, nest) && is_pure_index_expr(*i->index, nest + 1);
    if (auto* d = ast_as<const DerefExpr*>(&e)) return d->operand && is_pure_index_expr(*d->operand, nest);
    if (auto* b = ast_as<const BinExpr*>(&e))
        return b->lhs && b->rhs && is_pure_index_expr(*b->lhs, nest) && is_pure_index_expr(*b->rhs, nest);
    if (auto* u = ast_as<const UnaryExpr*>(&e)) return u->operand && is_pure_index_expr(*u->operand, nest);
    if (auto* c = ast_as<const CastExpr*>(&e)) return c->operand && is_pure_index_expr(*c->operand, nest);
    return false;
}
inline bool is_pure_path(const Expr& e, int nest = 0) {
    if (ast_as<const Ident*>(&e)) return true;
    if (auto* f = ast_as<const FieldExpr*>(&e)) return f->base && is_pure_path(*f->base, nest);
    if (auto* i = ast_as<const IndexExpr*>(&e))
        return i->base && i->index && is_pure_path(*i->base, nest) && is_pure_index_expr(*i->index, nest + 1);
    if (auto* d = ast_as<const DerefExpr*>(&e)) return d->operand && is_pure_path(*d->operand, nest);
    return false;
}
// The nodes clone_pure has copied for the program being checked (sema() starts it at 0). A list access copies its path, and a path inside an
// index is copied again by the access around it, so many deep paths in one program add up; sema refuses the program past kMaxClonedPathNodes.
inline int64_t& cloned_path_nodes() { thread_local int64_t n = 0; return n; }
inline constexpr int64_t kMaxClonedPathNodes = int64_t(1) << 16;
// Syntax-only copy of a pure path (names, ops, literal values, field names, loc, the cast target).
// Never copies `ty` or any checker-set flag, so the clone is checked from scratch.
inline ExprPtr clone_pure(const Expr& e) {
    ++cloned_path_nodes();
    ExprPtr out;
    if (auto* x = ast_as<const Ident*>(&e)) {
        auto n = std::make_unique<Ident>(); n->name = x->name; out = std::move(n);
    } else if (auto* x = ast_as<const IntLit*>(&e)) {
        auto n = std::make_unique<IntLit>(); n->v = x->v; n->computed = x->computed; out = std::move(n);
    } else if (auto* x = ast_as<const BoolLit*>(&e)) {
        auto n = std::make_unique<BoolLit>(); n->v = x->v; out = std::move(n);
    } else if (auto* x = ast_as<const FieldExpr*>(&e)) {
        auto n = std::make_unique<FieldExpr>(); n->field = x->field; n->from_len_call = x->from_len_call;
        n->tc_internal = x->tc_internal; n->base = clone_pure(*x->base); out = std::move(n);
    } else if (auto* x = ast_as<const IndexExpr*>(&e)) {
        auto n = std::make_unique<IndexExpr>(); n->base = clone_pure(*x->base); n->index = clone_pure(*x->index);
        out = std::move(n);
    } else if (auto* x = ast_as<const DerefExpr*>(&e)) {
        auto n = std::make_unique<DerefExpr>(); n->operand = clone_pure(*x->operand); out = std::move(n);
    } else if (auto* x = ast_as<const BinExpr*>(&e)) {
        auto n = std::make_unique<BinExpr>(); n->op = x->op; n->lhs = clone_pure(*x->lhs);
        n->rhs = clone_pure(*x->rhs); out = std::move(n);
    } else if (auto* x = ast_as<const UnaryExpr*>(&e)) {
        auto n = std::make_unique<UnaryExpr>(); n->op = x->op; n->operand = clone_pure(*x->operand); out = std::move(n);
    } else if (auto* x = ast_as<const CastExpr*>(&e)) {
        auto n = std::make_unique<CastExpr>(); n->to = x->to; n->operand = clone_pure(*x->operand);
        n->enum_check = x->enum_check; n->enum_ranges = x->enum_ranges; n->enum_trap = x->enum_trap; out = std::move(n);
    }
    if (out) out->loc = e.loc;
    return out;
}

}  // namespace ember::tc
