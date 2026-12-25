// shader_ast.hpp - a small pre-order walker over every expression of a parsed (or checked) function body.
// Used by the shader pre-pass (console_shader.cpp) before sema, and by the GLSL writer after it. Only expression
// children are visited here; statements are walked by `visit_block`.
#pragma once
#include "ast.hpp"

#include <functional>

namespace ember::shaderkit {

using ExprFn = std::function<void(Expr&)>;

inline void visit_expr(Expr& e, const ExprFn& f);

inline void visit_block(Block& b, const ExprFn& f);

inline void visit_stmt(Stmt& s, const ExprFn& f) {
    if (auto* x = dynamic_cast<ExprStmt*>(&s)) { if (x->expr) visit_expr(*x->expr, f); return; }
    if (auto* x = dynamic_cast<LetStmt*>(&s)) { if (x->init) visit_expr(*x->init, f); return; }
    if (auto* x = dynamic_cast<DeleteStmt*>(&s)) { if (x->expr) visit_expr(*x->expr, f); return; }
    if (auto* x = dynamic_cast<IfStmt*>(&s)) {
        if (x->cond) visit_expr(*x->cond, f);
        visit_block(x->then_b, f);
        if (x->has_else) visit_block(x->else_b, f);
        return;
    }
    if (auto* x = dynamic_cast<WhileStmt*>(&s)) { if (x->cond) visit_expr(*x->cond, f); visit_block(x->body, f); return; }
    if (auto* x = dynamic_cast<ForStmt*>(&s)) {
        if (x->init && x->init->init) visit_expr(*x->init->init, f);
        if (x->cond) visit_expr(*x->cond, f);
        if (x->step) visit_expr(*x->step, f);
        visit_block(x->body, f);
        return;
    }
    if (auto* x = dynamic_cast<DoWhileStmt*>(&s)) { visit_block(x->body, f); if (x->cond) visit_expr(*x->cond, f); return; }
    if (auto* x = dynamic_cast<ForEachStmt*>(&s)) { if (x->iter) visit_expr(*x->iter, f); visit_block(x->body, f); return; }
    if (auto* x = dynamic_cast<ReturnStmt*>(&s)) { if (x->value) visit_expr(*x->value, f); return; }
    if (auto* x = dynamic_cast<DeferStmt*>(&s)) { if (x->expr) visit_expr(*x->expr, f); return; }
    if (auto* x = dynamic_cast<BlockStmt*>(&s)) { visit_block(x->block, f); return; }
    if (auto* x = dynamic_cast<SwitchStmt*>(&s)) {
        if (x->subject) visit_expr(*x->subject, f);
        for (auto& c : x->cases) { if (c.value) visit_expr(*c.value, f); visit_block(c.body, f); }
        return;
    }
    if (auto* x = dynamic_cast<MatchStmt*>(&s)) {
        if (x->subject) visit_expr(*x->subject, f);
        for (auto& a : x->arms) {
            if (a.pattern) visit_expr(*a.pattern, f);
            if (a.guard) visit_expr(*a.guard, f);
            visit_block(a.body, f);
        }
        return;
    }
    if (auto* x = dynamic_cast<TryCatchStmt*>(&s)) { visit_block(x->try_body, f); visit_block(x->catch_body, f); return; }
    if (auto* x = dynamic_cast<ThrowStmt*>(&s)) { if (x->value) visit_expr(*x->value, f); return; }
    if (auto* x = dynamic_cast<YieldStmt*>(&s)) { if (x->value) visit_expr(*x->value, f); return; }
    if (auto* x = dynamic_cast<StaticAssertStmt*>(&s)) { if (x->cond) visit_expr(*x->cond, f); return; }
}

inline void visit_block(Block& b, const ExprFn& f) {
    for (auto& s : b.stmts) if (s) visit_stmt(*s, f);
}

inline void visit_expr(Expr& e, const ExprFn& f) {
    f(e);
    if (auto* x = dynamic_cast<BinExpr*>(&e)) { if (x->lhs) visit_expr(*x->lhs, f); if (x->rhs) visit_expr(*x->rhs, f); return; }
    if (auto* x = dynamic_cast<UnaryExpr*>(&e)) { if (x->operand) visit_expr(*x->operand, f); return; }
    if (auto* x = dynamic_cast<CastExpr*>(&e)) { if (x->operand) visit_expr(*x->operand, f); return; }
    if (auto* x = dynamic_cast<FnHandleExpr*>(&e)) { if (x->operand) visit_expr(*x->operand, f); return; }
    if (auto* x = dynamic_cast<CallExpr*>(&e)) {
        for (auto& a : x->args) if (a) visit_expr(*a, f);
        if (x->receiver) visit_expr(*x->receiver, f);
        if (x->indirect_target) visit_expr(*x->indirect_target, f);
        if (x->lambda_target) visit_expr(*x->lambda_target, f);
        return;
    }
    if (auto* x = dynamic_cast<IndexExpr*>(&e)) { if (x->base) visit_expr(*x->base, f); if (x->index) visit_expr(*x->index, f); return; }
    if (auto* x = dynamic_cast<FieldExpr*>(&e)) { if (x->base) visit_expr(*x->base, f); return; }
    if (auto* x = dynamic_cast<ViewExpr*>(&e)) {
        if (x->base) visit_expr(*x->base, f);
        if (x->lo) visit_expr(*x->lo, f);
        if (x->hi) visit_expr(*x->hi, f);
        return;
    }
    if (auto* x = dynamic_cast<AssignExpr*>(&e)) { if (x->target) visit_expr(*x->target, f); if (x->value) visit_expr(*x->value, f); return; }
    if (auto* x = dynamic_cast<TernaryExpr*>(&e)) {
        if (x->cond) visit_expr(*x->cond, f);
        if (x->then_e) visit_expr(*x->then_e, f);
        if (x->else_e) visit_expr(*x->else_e, f);
        return;
    }
    if (auto* x = dynamic_cast<StructLit*>(&e)) { for (auto& p : x->fields) if (p.second) visit_expr(*p.second, f); return; }
    if (auto* x = dynamic_cast<ArrayLit*>(&e)) { for (auto& p : x->elements) if (p) visit_expr(*p, f); return; }
    if (auto* x = dynamic_cast<NewExpr*>(&e)) {
        for (auto& p : x->fields) if (p.second) visit_expr(*p.second, f);
        for (auto& p : x->args) if (p) visit_expr(*p, f);
        return;
    }
    if (auto* x = dynamic_cast<DerefExpr*>(&e)) { if (x->operand) visit_expr(*x->operand, f); return; }
}


// Can a loop's body end the loop early? A `break` that belongs to it (not to a loop inside it) or a `return` anywhere in it (plan 10.1).
inline bool block_exits(const Block& b, bool nested);
inline bool stmt_exits(const Stmt& s, bool nested) {
    if (dynamic_cast<const ReturnStmt*>(&s)) return true;
    if (dynamic_cast<const BreakStmt*>(&s)) return !nested;
    if (auto* x = dynamic_cast<const IfStmt*>(&s)) return block_exits(x->then_b, nested) || (x->has_else && block_exits(x->else_b, nested));
    if (auto* x = dynamic_cast<const ForStmt*>(&s)) return block_exits(x->body, true);
    if (auto* x = dynamic_cast<const WhileStmt*>(&s)) return block_exits(x->body, true);
    if (auto* x = dynamic_cast<const DoWhileStmt*>(&s)) return block_exits(x->body, true);
    if (auto* x = dynamic_cast<const ForEachStmt*>(&s)) return block_exits(x->body, true);
    if (auto* x = dynamic_cast<const BlockStmt*>(&s)) return block_exits(x->block, nested);
    return false;
}
inline bool block_exits(const Block& b, bool nested) {
    for (const auto& s : b.stmts) if (s && stmt_exits(*s, nested)) return true;
    return false;
}
inline bool loop_has_exit(const ForStmt& f) { return block_exits(f.body, false); }

}  // namespace ember::shaderkit
