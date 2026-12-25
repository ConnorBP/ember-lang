// ast_cast.hpp - ast_as<T*>(p): what dynamic_cast<T*>(p) answers for the AST node classes, without the walk through the type_info tree.
//
// Why: the front end asks "is this node a CallExpr?" hundreds of thousands of times per game, and __dynamic_cast is expensive (on the handheld's
// Cortex-A35 it was half of the whole load of a big game). A node class that nothing derives from (a leaf) is the node's own dynamic type exactly
// when its type_info is the very one of the class: one load of the vtable's type_info pointer and one compare.
//
// Safe by default: only the classes listed below take the fast path; every other target (a new node class, a base such as Expr) goes through
// dynamic_cast as before. A class on the list must have no derived class: each is declared `final` in ast.hpp and the static_assert below
// refuses to build a listed class that is not, so the exact test and dynamic_cast cannot differ. With EMBER_AST_CAST_CHECK defined every
// call also aborts if it disagrees with dynamic_cast.
#pragma once
#include "ast.hpp"

#include <cstdlib>
#include <type_traits>
#include <typeinfo>

namespace ember {

template <class T> inline constexpr bool ast_leaf_v = false;
#define EMBER_AST_LEAF(T) template <> inline constexpr bool ast_leaf_v<T> = true;
EMBER_AST_LEAF(IntLit) EMBER_AST_LEAF(FloatLit) EMBER_AST_LEAF(BoolLit) EMBER_AST_LEAF(NullLit) EMBER_AST_LEAF(StringLit)
EMBER_AST_LEAF(Ident) EMBER_AST_LEAF(BinExpr) EMBER_AST_LEAF(UnaryExpr) EMBER_AST_LEAF(CastExpr) EMBER_AST_LEAF(FnHandleExpr)
EMBER_AST_LEAF(CallExpr) EMBER_AST_LEAF(IndexExpr) EMBER_AST_LEAF(FieldExpr) EMBER_AST_LEAF(ViewExpr) EMBER_AST_LEAF(AssignExpr)
EMBER_AST_LEAF(TernaryExpr) EMBER_AST_LEAF(SizeofExpr) EMBER_AST_LEAF(OffsetofExpr) EMBER_AST_LEAF(StructLit) EMBER_AST_LEAF(ArrayLit)
EMBER_AST_LEAF(EnumAccessExpr) EMBER_AST_LEAF(NewExpr) EMBER_AST_LEAF(DerefExpr) EMBER_AST_LEAF(LambdaExpr)
EMBER_AST_LEAF(ExprStmt) EMBER_AST_LEAF(LetStmt) EMBER_AST_LEAF(DeleteStmt) EMBER_AST_LEAF(IfStmt) EMBER_AST_LEAF(WhileStmt)
EMBER_AST_LEAF(ForStmt) EMBER_AST_LEAF(DoWhileStmt) EMBER_AST_LEAF(ForEachStmt) EMBER_AST_LEAF(ReturnStmt) EMBER_AST_LEAF(BreakStmt)
EMBER_AST_LEAF(ContinueStmt) EMBER_AST_LEAF(DeferStmt) EMBER_AST_LEAF(BlockStmt) EMBER_AST_LEAF(SwitchStmt) EMBER_AST_LEAF(MatchStmt)
EMBER_AST_LEAF(TryCatchStmt) EMBER_AST_LEAF(ThrowStmt) EMBER_AST_LEAF(YieldStmt) EMBER_AST_LEAF(StaticAssertStmt)
#undef EMBER_AST_LEAF

// P is a pointer type (`T*` or `const T*`); S the static type of the argument's pointee (a polymorphic base).
template <class P, class S>
inline P ast_as(S* p) {
    using T = std::remove_cv_t<std::remove_pointer_t<P>>;
    if constexpr (ast_leaf_v<T>) {
        static_assert(std::is_final_v<T>, "ast_as: a class on the leaf list must be final (a derived class would get another answer than dynamic_cast)");
        static_assert(std::is_base_of_v<std::remove_cv_t<S>, T>, "ast_as: the argument must point to a base of the target class");
        P r = (p && &typeid(*p) == &typeid(T)) ? static_cast<P>(p) : nullptr;
#ifdef EMBER_AST_CAST_CHECK
        if (r != dynamic_cast<P>(p)) std::abort();
#endif
        return r;
    } else {
        return dynamic_cast<P>(p);
    }
}

}  // namespace ember
