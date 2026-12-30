// Shared exhaustive AST walker + unwind-pad analysis (GA-LANG-01). Used by the
// Win64 tree-walker (codegen.cpp) and the ThinIR lowering (thin_lower.cpp).
#pragma once
#include "ast.hpp"
#include "ast_cast.hpp"
#include <functional>

namespace ember {

// Generic, exhaustive AST walker used by the tree-walker's analyses that must
// not silently miss a statement/expression kind (pin eligibility, by-ref
// capture collection, try detection). `sf` sees every Stmt, `ef` every Expr.
// Does NOT descend into a LambdaExpr's body (that is a separate function).
// Recursion is bounded by the parser/sema depth limits already applied to the
// same tree.
struct AstVisitor {
    std::function<void(const Stmt&)> sf;
    std::function<void(const Expr&)> ef;
    void block(const Block& b) { for (auto& s : b.stmts) if (s) stmt(*s); }
    void opt(const ExprPtr& p) { if (p) expr(*p); }
    void stmt(const Stmt& s) {
        if (sf) sf(s);
        if (auto* ls = ast_as<const LetStmt*>(&s)) { opt(ls->init); return; }
        if (auto* es = ast_as<const ExprStmt*>(&s)) { opt(es->expr); return; }
        if (auto* rs = ast_as<const ReturnStmt*>(&s)) { opt(rs->value); return; }
        if (auto* ds = ast_as<const DeferStmt*>(&s)) { opt(ds->expr); return; }
        if (auto* dl = ast_as<const DeleteStmt*>(&s)) { opt(dl->expr); return; }
        if (auto* is = ast_as<const IfStmt*>(&s)) {
            opt(is->cond); block(is->then_b); if (is->has_else) block(is->else_b); return;
        }
        if (auto* ws = ast_as<const WhileStmt*>(&s)) { opt(ws->cond); block(ws->body); return; }
        if (auto* dw = ast_as<const DoWhileStmt*>(&s)) { block(dw->body); opt(dw->cond); return; }
        if (auto* fe = ast_as<const ForEachStmt*>(&s)) { opt(fe->iter); block(fe->body); return; }
        if (auto* fs = ast_as<const ForStmt*>(&s)) {
            if (fs->init) stmt(*fs->init); opt(fs->cond); opt(fs->step); block(fs->body); return;
        }
        if (auto* bs = ast_as<const BlockStmt*>(&s)) { block(bs->block); return; }
        if (auto* sw = ast_as<const SwitchStmt*>(&s)) {
            opt(sw->subject);
            for (auto& c : sw->cases) { opt(c.value); opt(c.value_hi); for (auto& a : c.alts) { opt(a.lo); opt(a.hi); } block(c.body); }
            return;
        }
        if (auto* ms = ast_as<const MatchStmt*>(&s)) {
            opt(ms->subject);
            for (auto& arm : ms->arms) {
                opt(arm.pattern); opt(arm.pattern_hi); for (auto& a : arm.alts) { opt(a.lo); opt(a.hi); } opt(arm.guard);
                for (auto& f : arm.struct_pat.fields) opt(f.literal);
                block(arm.body);
            }
            return;
        }
        if (auto* tc = ast_as<const TryCatchStmt*>(&s)) { block(tc->try_body); for (const auto& cc : tc->catches) block(cc.body); return; }
        if (auto* th = ast_as<const ThrowStmt*>(&s)) { opt(th->value); return; }
        if (auto* ys = ast_as<const YieldStmt*>(&s)) { opt(ys->value); return; }
    }
    void expr(const Expr& x) {
        if (ef) ef(x);
        if (auto* c = ast_as<const CallExpr*>(&x)) {
            opt(c->receiver); opt(c->indirect_target); opt(c->lambda_target);
            for (auto& a : c->args) opt(a);
            return;
        }
        if (auto* b = ast_as<const BinExpr*>(&x)) { opt(b->lhs); opt(b->rhs); return; }
        if (auto* u = ast_as<const UnaryExpr*>(&x)) { opt(u->operand); return; }
        if (auto* c = ast_as<const CastExpr*>(&x)) { opt(c->operand); return; }
        if (auto* t = ast_as<const TernaryExpr*>(&x)) { opt(t->cond); opt(t->then_e); opt(t->else_e); return; }
        if (auto* a = ast_as<const AssignExpr*>(&x)) { opt(a->target); opt(a->value); return; }
        if (auto* ix = ast_as<const IndexExpr*>(&x)) { opt(ix->base); opt(ix->index); return; }
        if (auto* fx = ast_as<const FieldExpr*>(&x)) { opt(fx->base); return; }
        if (auto* v = ast_as<const ViewExpr*>(&x)) { opt(v->base); opt(v->lo); opt(v->hi); return; }
        if (auto* sl = ast_as<const StructLit*>(&x)) { for (auto& kv : sl->fields) opt(kv.second); return; }
        if (auto* ne = ast_as<const NewExpr*>(&x)) {
            for (auto& kv : ne->fields) opt(kv.second);
            for (auto& a : ne->args) opt(a);
            return;
        }
        if (auto* d = ast_as<const DerefExpr*>(&x)) { opt(d->operand); return; }
        if (auto* al = ast_as<const ArrayLit*>(&x)) { for (auto& el : al->elements) opt(el); return; }
    }
};

// A CallExpr that can run script code (and so can raise a script `throw`).
// Natives never raise script exceptions; elided calls emit nothing.
inline bool call_may_throw_script(const CallExpr& c) { return !c.is_native && !c.elided; }

// True when any statement/expression under `s` is a script call.
inline bool stmt_may_call_script(const Stmt& s) {
    bool found = false;
    AstVisitor v;
    v.ef = [&](const Expr& x) {
        if (auto* c = ast_as<const CallExpr*>(&x)) if (call_may_throw_script(*c)) found = true;
    };
    v.stmt(s);
    return found;
}

// Per-block unwind-pad plan. `install_at` is the block's first direct DeferStmt
// when a script call can run after it (a callee's throw would otherwise skip the
// pending defer). The first defer's own expression is excluded: when it runs it
// is the last pending defer of the block. `repush`: a direct defer other than the
// first contains a script call, so a throwing defer must re-enter the pad.
struct UnwindPadInfo { const DeferStmt* install_at = nullptr; bool repush = false; };
inline UnwindPadInfo unwind_pad_info(const Block& b) {
    UnwindPadInfo info;
    size_t k0 = 0;
    for (; k0 < b.stmts.size(); ++k0)
        if (ast_as<const DeferStmt*>(b.stmts[k0].get())) break;
    if (k0 == b.stmts.size()) return info;
    bool later_call = false;
    for (size_t j = k0 + 1; j < b.stmts.size(); ++j) {
        if (!b.stmts[j] || !stmt_may_call_script(*b.stmts[j])) continue;
        later_call = true;
        if (ast_as<const DeferStmt*>(b.stmts[j].get())) info.repush = true;
    }
    if (later_call) info.install_at = static_cast<const DeferStmt*>(b.stmts[k0].get());
    return info;
}
// True when `b` or any block nested in it installs an unwind pad.
inline bool block_installs_unwind_pad(const Block& b) {
    bool found = false;
    AstVisitor v;
    v.sf = [&](const Stmt& s) {
        if (found) return;
        auto sub = [&](const Block& bb) { if (unwind_pad_info(bb).install_at) found = true; };
        if (auto* is = ast_as<const IfStmt*>(&s)) { sub(is->then_b); if (is->has_else) sub(is->else_b); }
        else if (auto* ws = ast_as<const WhileStmt*>(&s)) sub(ws->body);
        else if (auto* dw = ast_as<const DoWhileStmt*>(&s)) sub(dw->body);
        else if (auto* fe = ast_as<const ForEachStmt*>(&s)) sub(fe->body);
        else if (auto* fs = ast_as<const ForStmt*>(&s)) sub(fs->body);
        else if (auto* bs = ast_as<const BlockStmt*>(&s)) sub(bs->block);
        else if (auto* sw = ast_as<const SwitchStmt*>(&s)) { for (auto& c : sw->cases) sub(c.body); }
        else if (auto* ms = ast_as<const MatchStmt*>(&s)) { for (auto& a : ms->arms) sub(a.body); }
        else if (auto* tc = ast_as<const TryCatchStmt*>(&s)) { sub(tc->try_body); for (const auto& cc : tc->catches) sub(cc.body); }
    };
    v.block(b);
    if (unwind_pad_info(b).install_at) found = true;
    return found;
}

} // namespace ember
