// shader_ast.hpp - a small pre-order walker over every expression of a parsed (or checked) function body.
// Used by the shader pre-pass (console_shader.cpp) before sema, and by the GLSL writer after it. Only expression
// children are visited here; statements are walked by `visit_block`.
#pragma once
#include "ast.hpp"
#include "ast_cast.hpp"
#include "safety.hpp"

#include <functional>

namespace ember::shaderkit {

using ExprFn = std::function<void(Expr&)>;   // (kept for callers that name it; the walkers below are templates, a lambda is called directly)

// Before the host's stack (1 MB at the least) is used up, a plain refusal: asked at every step of the walks over a shader, a million times while a big game loads, so the question stands in line
// (as a call it was 8 of the 1,520 ms that Cairnlight takes to its first picture on the handheld)
inline void shader_stack() { if (safety::stack_exhausted()) safety::throw_depth("shader pass"); }

inline std::string commas(int64_t v) {   // 91000 -> "91,000"
    std::string d = std::to_string(v), r;
    for (size_t i = 0; i < d.size(); ++i) { if (i && (d.size() - i) % 3 == 0) r += ','; r += d[i]; }
    return r;
}

template <class F> inline void visit_expr(Expr& e, const F& f);

template <class F> inline void visit_block(Block& b, const F& f);

template <class F> inline void visit_stmt(Stmt& s, const F& f) {
    if (auto* x = ast_as<ExprStmt*>(&s)) { if (x->expr) visit_expr(*x->expr, f); return; }
    if (auto* x = ast_as<LetStmt*>(&s)) { if (x->init) visit_expr(*x->init, f); return; }
    if (auto* x = ast_as<DeleteStmt*>(&s)) { if (x->expr) visit_expr(*x->expr, f); return; }
    if (auto* x = ast_as<IfStmt*>(&s)) {
        if (x->cond) visit_expr(*x->cond, f);
        visit_block(x->then_b, f);
        if (x->has_else) visit_block(x->else_b, f);
        return;
    }
    if (auto* x = ast_as<WhileStmt*>(&s)) { if (x->cond) visit_expr(*x->cond, f); visit_block(x->body, f); return; }
    if (auto* x = ast_as<ForStmt*>(&s)) {
        if (x->init && x->init->init) visit_expr(*x->init->init, f);
        if (x->cond) visit_expr(*x->cond, f);
        if (x->step) visit_expr(*x->step, f);
        visit_block(x->body, f);
        return;
    }
    if (auto* x = ast_as<DoWhileStmt*>(&s)) { visit_block(x->body, f); if (x->cond) visit_expr(*x->cond, f); return; }
    if (auto* x = ast_as<ForEachStmt*>(&s)) { if (x->iter) visit_expr(*x->iter, f); visit_block(x->body, f); return; }
    if (auto* x = ast_as<ReturnStmt*>(&s)) { if (x->value) visit_expr(*x->value, f); return; }
    if (auto* x = ast_as<DeferStmt*>(&s)) { if (x->expr) visit_expr(*x->expr, f); return; }
    if (auto* x = ast_as<BlockStmt*>(&s)) { visit_block(x->block, f); return; }
    if (auto* x = ast_as<SwitchStmt*>(&s)) {
        if (x->subject) visit_expr(*x->subject, f);
        for (auto& c : x->cases) { if (c.value) visit_expr(*c.value, f); visit_block(c.body, f); }
        return;
    }
    if (auto* x = ast_as<MatchStmt*>(&s)) {
        if (x->subject) visit_expr(*x->subject, f);
        for (auto& a : x->arms) {
            if (a.pattern) visit_expr(*a.pattern, f);
            if (a.guard) visit_expr(*a.guard, f);
            visit_block(a.body, f);
        }
        return;
    }
    if (auto* x = ast_as<TryCatchStmt*>(&s)) { visit_block(x->try_body, f); for (auto& cc : x->catches) visit_block(cc.body, f); return; }
    if (auto* x = ast_as<ThrowStmt*>(&s)) { if (x->value) visit_expr(*x->value, f); return; }
    if (auto* x = ast_as<YieldStmt*>(&s)) { if (x->value) visit_expr(*x->value, f); return; }
    if (auto* x = ast_as<StaticAssertStmt*>(&s)) { if (x->cond) visit_expr(*x->cond, f); return; }
}

template <class F> inline void visit_block(Block& b, const F& f) {
    for (auto& s : b.stmts) if (s) visit_stmt(*s, f);
}

template <class F> inline void visit_expr(Expr& e, const F& f) {
    shader_stack();   // a long sum or deep brackets
    f(e);
    if (auto* x = ast_as<BinExpr*>(&e)) { if (x->lhs) visit_expr(*x->lhs, f); if (x->rhs) visit_expr(*x->rhs, f); return; }
    if (auto* x = ast_as<UnaryExpr*>(&e)) { if (x->operand) visit_expr(*x->operand, f); return; }
    if (auto* x = ast_as<CastExpr*>(&e)) { if (x->operand) visit_expr(*x->operand, f); return; }
    if (auto* x = ast_as<FnHandleExpr*>(&e)) { if (x->operand) visit_expr(*x->operand, f); return; }
    if (auto* x = ast_as<CallExpr*>(&e)) {
        for (auto& a : x->args) if (a) visit_expr(*a, f);
        if (x->receiver) visit_expr(*x->receiver, f);
        if (x->indirect_target) visit_expr(*x->indirect_target, f);
        if (x->lambda_target) visit_expr(*x->lambda_target, f);
        return;
    }
    if (auto* x = ast_as<IndexExpr*>(&e)) { if (x->base) visit_expr(*x->base, f); if (x->index) visit_expr(*x->index, f); return; }
    if (auto* x = ast_as<FieldExpr*>(&e)) { if (x->base) visit_expr(*x->base, f); return; }
    if (auto* x = ast_as<ViewExpr*>(&e)) {
        if (x->base) visit_expr(*x->base, f);
        if (x->lo) visit_expr(*x->lo, f);
        if (x->hi) visit_expr(*x->hi, f);
        return;
    }
    if (auto* x = ast_as<AssignExpr*>(&e)) { if (x->target) visit_expr(*x->target, f); if (x->value) visit_expr(*x->value, f); return; }
    if (auto* x = ast_as<TernaryExpr*>(&e)) {
        if (x->cond) visit_expr(*x->cond, f);
        if (x->then_e) visit_expr(*x->then_e, f);
        if (x->else_e) visit_expr(*x->else_e, f);
        return;
    }
    if (auto* x = ast_as<StructLit*>(&e)) { for (auto& p : x->fields) if (p.second) visit_expr(*p.second, f); return; }
    if (auto* x = ast_as<ArrayLit*>(&e)) { for (auto& p : x->elements) if (p) visit_expr(*p, f); return; }
    if (auto* x = ast_as<NewExpr*>(&e)) {
        for (auto& p : x->fields) if (p.second) visit_expr(*p.second, f);
        for (auto& p : x->args) if (p) visit_expr(*p, f);
        return;
    }
    if (auto* x = ast_as<DerefExpr*>(&e)) { if (x->operand) visit_expr(*x->operand, f); return; }
}


// Can a loop's body end the loop early? A `break` that belongs to it (not to a loop inside it) or a `return` anywhere in it (plan 10.1).
inline bool block_exits(const Block& b, bool nested);
inline bool stmt_exits(const Stmt& s, bool nested) {
    if (ast_as<const ReturnStmt*>(&s)) return true;
    if (ast_as<const BreakStmt*>(&s)) return !nested;
    if (auto* x = ast_as<const IfStmt*>(&s)) return block_exits(x->then_b, nested) || (x->has_else && block_exits(x->else_b, nested));
    if (auto* x = ast_as<const ForStmt*>(&s)) return block_exits(x->body, true);
    if (auto* x = ast_as<const WhileStmt*>(&s)) return block_exits(x->body, true);
    if (auto* x = ast_as<const DoWhileStmt*>(&s)) return block_exits(x->body, true);
    if (auto* x = ast_as<const ForEachStmt*>(&s)) return block_exits(x->body, true);
    if (auto* x = ast_as<const BlockStmt*>(&s)) return block_exits(x->block, nested);
    if (auto* x = ast_as<const SwitchStmt*>(&s)) { for (const auto& c : x->cases) if (block_exits(c.body, true)) return true; return false; }   // (a `break` in a switch leaves the switch, a `return` leaves the shader)
    return false;
}
inline bool block_exits(const Block& b, bool nested) {
    for (const auto& s : b.stmts) if (s && stmt_exits(*s, nested)) return true;
    return false;
}
inline bool loop_has_exit(const ForStmt& f) { return block_exits(f.body, false); }

}  // namespace ember::shaderkit
