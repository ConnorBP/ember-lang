// Shared exhaustive AST walker + unwind-pad analysis (GA-LANG-01). Used by the
// Win64 tree-walker (codegen.cpp) and the ThinIR lowering (thin_lower.cpp).
#pragma once
#include "ast.hpp"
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
        if (auto* ls = dynamic_cast<const LetStmt*>(&s)) { opt(ls->init); return; }
        if (auto* es = dynamic_cast<const ExprStmt*>(&s)) { opt(es->expr); return; }
        if (auto* rs = dynamic_cast<const ReturnStmt*>(&s)) { opt(rs->value); return; }
        if (auto* ds = dynamic_cast<const DeferStmt*>(&s)) { opt(ds->expr); return; }
        if (auto* dl = dynamic_cast<const DeleteStmt*>(&s)) { opt(dl->expr); return; }
        if (auto* is = dynamic_cast<const IfStmt*>(&s)) {
            opt(is->cond); block(is->then_b); if (is->has_else) block(is->else_b); return;
        }
        if (auto* ws = dynamic_cast<const WhileStmt*>(&s)) { opt(ws->cond); block(ws->body); return; }
        if (auto* dw = dynamic_cast<const DoWhileStmt*>(&s)) { block(dw->body); opt(dw->cond); return; }
        if (auto* fe = dynamic_cast<const ForEachStmt*>(&s)) { opt(fe->iter); block(fe->body); return; }
        if (auto* fs = dynamic_cast<const ForStmt*>(&s)) {
            if (fs->init) stmt(*fs->init); opt(fs->cond); opt(fs->step); block(fs->body); return;
        }
        if (auto* bs = dynamic_cast<const BlockStmt*>(&s)) { block(bs->block); return; }
        if (auto* sw = dynamic_cast<const SwitchStmt*>(&s)) {
            opt(sw->subject);
            for (auto& c : sw->cases) { opt(c.value); opt(c.value_hi); for (auto& a : c.alts) { opt(a.lo); opt(a.hi); } block(c.body); }
            return;
        }
        if (auto* ms = dynamic_cast<const MatchStmt*>(&s)) {
            opt(ms->subject);
            for (auto& arm : ms->arms) {
                opt(arm.pattern); opt(arm.pattern_hi); for (auto& a : arm.alts) { opt(a.lo); opt(a.hi); } opt(arm.guard);
                for (auto& f : arm.struct_pat.fields) opt(f.literal);
                block(arm.body);
            }
            return;
        }
        if (auto* tc = dynamic_cast<const TryCatchStmt*>(&s)) { block(tc->try_body); block(tc->catch_body); return; }
        if (auto* th = dynamic_cast<const ThrowStmt*>(&s)) { opt(th->value); return; }
        if (auto* ys = dynamic_cast<const YieldStmt*>(&s)) { opt(ys->value); return; }
    }
    void expr(const Expr& x) {
        if (ef) ef(x);
        if (auto* c = dynamic_cast<const CallExpr*>(&x)) {
            opt(c->receiver); opt(c->indirect_target); opt(c->lambda_target);
            for (auto& a : c->args) opt(a);
            return;
        }
        if (auto* b = dynamic_cast<const BinExpr*>(&x)) { opt(b->lhs); opt(b->rhs); return; }
        if (auto* u = dynamic_cast<const UnaryExpr*>(&x)) { opt(u->operand); return; }
        if (auto* c = dynamic_cast<const CastExpr*>(&x)) { opt(c->operand); return; }
        if (auto* t = dynamic_cast<const TernaryExpr*>(&x)) { opt(t->cond); opt(t->then_e); opt(t->else_e); return; }
        if (auto* a = dynamic_cast<const AssignExpr*>(&x)) { opt(a->target); opt(a->value); return; }
        if (auto* ix = dynamic_cast<const IndexExpr*>(&x)) { opt(ix->base); opt(ix->index); return; }
        if (auto* fx = dynamic_cast<const FieldExpr*>(&x)) { opt(fx->base); return; }
        if (auto* v = dynamic_cast<const ViewExpr*>(&x)) { opt(v->base); opt(v->lo); opt(v->hi); return; }
        if (auto* sl = dynamic_cast<const StructLit*>(&x)) { for (auto& kv : sl->fields) opt(kv.second); return; }
        if (auto* ne = dynamic_cast<const NewExpr*>(&x)) {
            for (auto& kv : ne->fields) opt(kv.second);
            for (auto& a : ne->args) opt(a);
            return;
        }
        if (auto* d = dynamic_cast<const DerefExpr*>(&x)) { opt(d->operand); return; }
        if (auto* al = dynamic_cast<const ArrayLit*>(&x)) { for (auto& el : al->elements) opt(el); return; }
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
        if (auto* c = dynamic_cast<const CallExpr*>(&x)) if (call_may_throw_script(*c)) found = true;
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
        if (dynamic_cast<const DeferStmt*>(b.stmts[k0].get())) break;
    if (k0 == b.stmts.size()) return info;
    bool later_call = false;
    for (size_t j = k0 + 1; j < b.stmts.size(); ++j) {
        if (!b.stmts[j] || !stmt_may_call_script(*b.stmts[j])) continue;
        later_call = true;
        if (dynamic_cast<const DeferStmt*>(b.stmts[j].get())) info.repush = true;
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
        if (auto* is = dynamic_cast<const IfStmt*>(&s)) { sub(is->then_b); if (is->has_else) sub(is->else_b); }
        else if (auto* ws = dynamic_cast<const WhileStmt*>(&s)) sub(ws->body);
        else if (auto* dw = dynamic_cast<const DoWhileStmt*>(&s)) sub(dw->body);
        else if (auto* fe = dynamic_cast<const ForEachStmt*>(&s)) sub(fe->body);
        else if (auto* fs = dynamic_cast<const ForStmt*>(&s)) sub(fs->body);
        else if (auto* bs = dynamic_cast<const BlockStmt*>(&s)) sub(bs->block);
        else if (auto* sw = dynamic_cast<const SwitchStmt*>(&s)) { for (auto& c : sw->cases) sub(c.body); }
        else if (auto* ms = dynamic_cast<const MatchStmt*>(&s)) { for (auto& a : ms->arms) sub(a.body); }
        else if (auto* tc = dynamic_cast<const TryCatchStmt*>(&s)) { sub(tc->try_body); sub(tc->catch_body); }
    };
    v.block(b);
    if (unwind_pad_info(b).install_at) found = true;
    return found;
}

} // namespace ember
