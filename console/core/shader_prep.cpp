// shader_prep.cpp - the language part of @shader, done on the parsed program before sema (docs/planning/plan_GPU_SHADERS.md 3.2):
//   * vec2 and vec3: two ordinary structs and ordinary functions (`ember_vec3`, `ember_v3add`, `ember_dot3` ...) are added to the cart, and the
//     operators + - * / and unary - on them, `vec2(..)`, `vec3(..)`, `dot`, `length`, `normalize`, `cross`, `dist` become calls of those
//     functions. They run on the CPU like any function; the GLSL writer turns the same calls back into GLSL's own operators.
//   * @grid(w, h, d) on a global array, and `grid[x, y, z]` to read or write it, with the range check built in (outside reads 0, writes do
//     nothing), also as plain generated functions (`__grid_get_<name>`, `__grid_set_<name>`).
//   * a function with a `u8[]` parameter that is called with a grid is copied for that grid (`walk(world, ...)` becomes `walk__world(...)`),
//     so a library can take the grid as an argument and a GPU needs no array parameters.
// Only carts with an @shader pass through here. Everything is source-level: sema, the ThinIR and both JITs see ordinary Ember.
#include "console_shader.hpp"

#include "lexer.hpp"
#include "parser.hpp"
#include "shader_ast.hpp"

#include <algorithm>
#include <functional>
#include <map>
#include <set>
#include <typeinfo>
#include <unordered_map>
#include <unordered_set>
#include "ast_cast.hpp"

namespace ember::console {
bool g_shader_see_gpu = true;
namespace {

using Slot = std::function<void(ExprPtr&)>;

// ast_as (one compare of a pointer): the library's `typeid(a) == typeid(b)` is a call that also compares the names of two different types letter by
// letter, and these walkers ask it several times for every node of the program, several times over at load.
template <class T, class B> inline T* exact_as(B& n) { return ast_as<T*>(&n); }

// every expression slot directly below `e` (not `e` itself)
template <class F> void each_child(Expr& e, const F& f) {
    shaderkit::shader_stack();   // every walk of the prepass comes through here: a plain refusal before the host's stack (1 MB at the least) is used up
    auto go = [&](ExprPtr& p) { if (p) f(p); };
    if (exact_as<Ident>(e) || exact_as<IntLit>(e) || exact_as<FloatLit>(e) || exact_as<BoolLit>(e) || exact_as<StringLit>(e)) return;   // leaves
    if (auto* x = exact_as<BinExpr>(e)) { go(x->lhs); go(x->rhs); return; }
    if (auto* x = exact_as<UnaryExpr>(e)) { go(x->operand); return; }
    if (auto* x = exact_as<CastExpr>(e)) { go(x->operand); return; }
    if (auto* x = exact_as<FnHandleExpr>(e)) { go(x->operand); return; }
    if (auto* x = exact_as<CallExpr>(e)) {
        for (auto& a : x->args) go(a);
        go(x->receiver); go(x->indirect_target); go(x->lambda_target);
        return;
    }
    if (auto* x = exact_as<IndexExpr>(e)) { go(x->base); go(x->index); for (auto& m : x->more) go(m); return; }
    if (auto* x = exact_as<FieldExpr>(e)) { go(x->base); return; }
    if (auto* x = exact_as<ViewExpr>(e)) { go(x->base); go(x->lo); go(x->hi); return; }
    if (auto* x = exact_as<AssignExpr>(e)) { go(x->target); go(x->value); return; }
    if (auto* x = exact_as<TernaryExpr>(e)) { go(x->cond); go(x->then_e); go(x->else_e); return; }
    if (auto* x = exact_as<StructLit>(e)) { for (auto& p : x->fields) go(p.second); return; }
    if (auto* x = exact_as<ArrayLit>(e)) { for (auto& p : x->elements) go(p); return; }
    if (auto* x = exact_as<NewExpr>(e)) { for (auto& p : x->fields) go(p.second); for (auto& p : x->args) go(p); return; }
    if (auto* x = exact_as<DerefExpr>(e)) { go(x->operand); return; }
}

// the statement's expression slots, in source order, and `blk` for every nested block
template <class F, class B> void each_stmt(Stmt& s, const F& f, const B& blk) {
    shaderkit::shader_stack();
    auto go = [&](ExprPtr& p) { if (p) f(p); };
    if (auto* x = exact_as<ExprStmt>(s)) { go(x->expr); return; }
    if (auto* x = exact_as<LetStmt>(s)) { go(x->init); return; }
    if (auto* x = exact_as<DeleteStmt>(s)) { go(x->expr); return; }
    if (auto* x = exact_as<IfStmt>(s)) { go(x->cond); blk(x->then_b); if (x->has_else) blk(x->else_b); return; }
    if (auto* x = exact_as<WhileStmt>(s)) { go(x->cond); blk(x->body); return; }
    if (auto* x = exact_as<ForStmt>(s)) {
        if (x->init) go(x->init->init);
        go(x->cond); go(x->step); blk(x->body);
        return;
    }
    if (auto* x = exact_as<DoWhileStmt>(s)) { blk(x->body); go(x->cond); return; }
    if (auto* x = exact_as<ForEachStmt>(s)) { go(x->iter); blk(x->body); return; }
    if (auto* x = exact_as<ReturnStmt>(s)) { go(x->value); return; }
    if (auto* x = exact_as<DeferStmt>(s)) { go(x->expr); return; }
    if (auto* x = exact_as<BlockStmt>(s)) { blk(x->block); return; }
    if (auto* x = exact_as<SwitchStmt>(s)) { go(x->subject); for (auto& c : x->cases) { go(c.value); blk(c.body); } return; }
    if (auto* x = exact_as<MatchStmt>(s)) { go(x->subject); for (auto& a : x->arms) { go(a.pattern); go(a.guard); blk(a.body); } return; }
    if (auto* x = exact_as<TryCatchStmt>(s)) { blk(x->try_body); for (auto& cc : x->catches) blk(cc.body); return; }
    if (auto* x = exact_as<ThrowStmt>(s)) { go(x->value); return; }
    if (auto* x = exact_as<YieldStmt>(s)) { go(x->value); return; }
}

// post-order over every expression slot of a block (children first), statements in source order; `pre` runs on each statement first
// (templates, not std::function: a call through std::function per node was a visible part of a Cairnlight load on the handheld)
template <class P, class F> void walk_block(Block& b, const P& pre, const F& f);
template <class F> void walk_slot(ExprPtr& p, const F& f) {
    each_child(*p, [&](ExprPtr& c) { walk_slot(c, f); });
    f(p);
}
template <class P, class F> void walk_block(Block& b, const P& pre, const F& f) {
    for (StmtPtr& sp : b.stmts) {
        if (!sp) continue;
        pre(*sp);
        each_stmt(*sp, [&](ExprPtr& p) { walk_slot(p, f); }, [&](Block& nb) { walk_block(nb, pre, f); });
    }
}

ExprPtr ident(const std::string& n, Loc l) {
    auto e = std::make_unique<Ident>();
    e->name = n;
    e->loc = l;
    return e;
}
ExprPtr call(const std::string& n, std::vector<ExprPtr> args, Loc l) {
    auto c = std::make_unique<CallExpr>();
    c->name = n;
    c->args = std::move(args);
    c->loc = l;
    return c;
}

// a copy of the simple expressions a compound grid assignment repeats: names, numbers, fields and arithmetic. Null when it is anything else.
ExprPtr clone_simple(const Expr& e) {
    if (auto* x = ast_as<const Ident*>(&e)) return ident(x->name, e.loc);
    if (auto* x = ast_as<const IntLit*>(&e)) { auto n = std::make_unique<IntLit>(); n->v = x->v; n->loc = e.loc; return n; }
    if (auto* x = ast_as<const FloatLit*>(&e)) { auto n = std::make_unique<FloatLit>(); n->v = x->v; n->is_f32 = x->is_f32; n->loc = e.loc; return n; }
    if (auto* x = ast_as<const FieldExpr*>(&e)) {
        auto b = clone_simple(*x->base);
        if (!b) return nullptr;
        auto n = std::make_unique<FieldExpr>();
        n->base = std::move(b); n->field = x->field; n->loc = e.loc;
        return n;
    }
    if (auto* x = ast_as<const BinExpr*>(&e)) {
        auto l = clone_simple(*x->lhs), r = clone_simple(*x->rhs);
        if (!l || !r) return nullptr;
        auto n = std::make_unique<BinExpr>();
        n->op = x->op; n->lhs = std::move(l); n->rhs = std::move(r); n->loc = e.loc;
        return n;
    }
    if (auto* x = ast_as<const UnaryExpr*>(&e)) {
        auto o = clone_simple(*x->operand);
        if (!o) return nullptr;
        auto n = std::make_unique<UnaryExpr>();
        n->op = x->op; n->operand = std::move(o); n->loc = e.loc;
        return n;
    }
    return nullptr;
}

const char kVecPrelude[] = R"EMBER(
struct vec2 { x: f32; y: f32; }
struct vec3 { x: f32; y: f32; z: f32; }
fn ember_vec2(x: f32, y: f32) -> vec2 { return vec2 { x: x, y: y }; }
fn ember_vec3(x: f32, y: f32, z: f32) -> vec3 { return vec3 { x: x, y: y, z: z }; }
fn ember_v2add(a: vec2, b: vec2) -> vec2 { return vec2 { x: a.x + b.x, y: a.y + b.y }; }
fn ember_v2sub(a: vec2, b: vec2) -> vec2 { return vec2 { x: a.x - b.x, y: a.y - b.y }; }
fn ember_v2mul(a: vec2, b: vec2) -> vec2 { return vec2 { x: a.x * b.x, y: a.y * b.y }; }
fn ember_v2div(a: vec2, b: vec2) -> vec2 { return vec2 { x: a.x / b.x, y: a.y / b.y }; }
fn ember_v2muls(a: vec2, s: f32) -> vec2 { return vec2 { x: a.x * s, y: a.y * s }; }
fn ember_v2smul(s: f32, a: vec2) -> vec2 { return vec2 { x: s * a.x, y: s * a.y }; }
fn ember_v2divs(a: vec2, s: f32) -> vec2 { return vec2 { x: a.x / s, y: a.y / s }; }
fn ember_v2neg(a: vec2) -> vec2 { return vec2 { x: 0.0 - a.x, y: 0.0 - a.y }; }
fn ember_v3add(a: vec3, b: vec3) -> vec3 { return vec3 { x: a.x + b.x, y: a.y + b.y, z: a.z + b.z }; }
fn ember_v3sub(a: vec3, b: vec3) -> vec3 { return vec3 { x: a.x - b.x, y: a.y - b.y, z: a.z - b.z }; }
fn ember_v3mul(a: vec3, b: vec3) -> vec3 { return vec3 { x: a.x * b.x, y: a.y * b.y, z: a.z * b.z }; }
fn ember_v3div(a: vec3, b: vec3) -> vec3 { return vec3 { x: a.x / b.x, y: a.y / b.y, z: a.z / b.z }; }
fn ember_v3muls(a: vec3, s: f32) -> vec3 { return vec3 { x: a.x * s, y: a.y * s, z: a.z * s }; }
fn ember_v3smul(s: f32, a: vec3) -> vec3 { return vec3 { x: s * a.x, y: s * a.y, z: s * a.z }; }
fn ember_v3divs(a: vec3, s: f32) -> vec3 { return vec3 { x: a.x / s, y: a.y / s, z: a.z / s }; }
fn ember_v3neg(a: vec3) -> vec3 { return vec3 { x: 0.0 - a.x, y: 0.0 - a.y, z: 0.0 - a.z }; }
fn ember_dot2(a: vec2, b: vec2) -> f32 { return a.x * b.x + a.y * b.y; }
fn ember_dot3(a: vec3, b: vec3) -> f32 { return a.x * b.x + a.y * b.y + a.z * b.z; }
fn ember_len2(a: vec2) -> f32 { return sqrt(a.x * a.x + a.y * a.y); }
fn ember_len3(a: vec3) -> f32 { return sqrt(a.x * a.x + a.y * a.y + a.z * a.z); }
fn ember_norm2(a: vec2) -> vec2 { let k: f32 = 1.0 / sqrt(a.x * a.x + a.y * a.y); return vec2 { x: a.x * k, y: a.y * k }; }
fn ember_norm3(a: vec3) -> vec3 { let k: f32 = 1.0 / sqrt(a.x * a.x + a.y * a.y + a.z * a.z); return vec3 { x: a.x * k, y: a.y * k, z: a.z * k }; }
fn ember_cross3(a: vec3, b: vec3) -> vec3 { return vec3 { x: a.y * b.z - a.z * b.y, y: a.z * b.x - a.x * b.z, z: a.x * b.y - a.y * b.x }; }
)EMBER";

// The grids a shader fills (plan_GPU_SHADERS 10.5 and 10.12): function name -> (grid number, 1 when its cells are f32). Set by shader_prepare before the
// prepass; `name[x, y]` then reads the grid (the console's own `__gget_i` / `__gget_f`).
thread_local const std::map<std::string, std::pair<int, bool>>* g_fillers = nullptr;   // per thread: two loads at once do not share it

struct Prep {
    Program& prog;
    const std::string& src;
    std::vector<ShaderDiag>& errs;
    std::unordered_map<std::string, const GlobalDecl*> globals;
    std::unordered_map<std::string, const StructDecl*> structs;
    std::unordered_map<std::string, const FuncDecl*> funcs;
    std::unordered_set<std::string> user_names;   // functions and structs the cart itself defines
    bool vec_on = false;
    bool vox_on = false;      // the cart reads the console's block world: `vox` is a grid with no array behind it (the cells are the core's)
    GlobalDecl vox_decl;

    void refuse(const Loc& l, const std::string& m) { errs.push_back({l.line, l.col, m}); }

    void reindex() {
        globals.clear(); structs.clear(); funcs.clear(); grid_params.clear();
        for (const GlobalDecl& g : prog.globals) globals[g.name] = &g;
        if (vox_on) globals["vox"] = &vox_decl;
        for (const StructDecl& s : prog.structs) structs[s.name] = &s;
        for (const FuncDecl& f : prog.funcs) funcs[f.name] = &f;
    }

    // ---- types as plain tags: "f32", "i64", "bool", a struct's name, or "" when not known ----
    static std::string tag(const Type* t) {
        if (!t) return "";
        if (t->is_slice || t->array_len > 0) return "";
        if (!t->struct_name.empty()) return t->struct_name;
        switch (t->prim) {
        case Prim::Bool: return "bool";
        case Prim::F32: return "f32";
        case Prim::F64: return "f64";
        case Prim::Void: return "";
        case Prim::I64: return "i64";
        default: return "int";   // the other whole numbers: 32 bits or less on a graphics chip already
        }
    }
    static int dim(const std::string& t) { return t == "vec2" ? 2 : (t == "vec3" ? 3 : 0); }

    std::string field_tag(const std::string& st, const std::string& f) {
        auto it = structs.find(st);
        if (it == structs.end()) return "";
        for (const FieldDecl& fd : it->second->fields)
            if (fd.name == f) return tag(fd.ty.get());
        return "";
    }

    std::map<std::string, std::string> locals;   // the function being rewritten

    // `wide`: also the types of the console's own words (`sin`, `floor`, `hash`, `frame` ...) and of a sum whose left side is one of them. Only
    // shader_wrap32 asks this way, for the numbers of the processor's version; everything else asks as before, so the text written for the chip stays.
    bool wide = false;
    std::string infer_wide(const Expr& e) { wide = true; std::string t = infer(e); wide = false; return t; }

    std::string infer(const Expr& e) {
        shaderkit::shader_stack();   // (a long sum is this deep: the stack of the host may be 1 MB)
        if (ast_as<const IntLit*>(&e)) return "i64";
        if (ast_as<const FloatLit*>(&e)) return "f32";
        if (ast_as<const BoolLit*>(&e)) return "bool";
        if (auto* x = ast_as<const Ident*>(&e)) {
            auto l = locals.find(x->name);
            if (l != locals.end()) return l->second;
            auto g = globals.find(x->name);
            if (g != globals.end()) return tag(g->second->ty.get());
            return "";
        }
        if (auto* x = ast_as<const FieldExpr*>(&e)) return field_tag(infer(*x->base), x->field);
        if (auto* x = ast_as<const CallExpr*>(&e)) {
            if (x->name == "__gget_f") return "f32";
            if (x->name == "__gget_i" || x->name == "__zdiv" || x->name == "__zmod") return "i64";
            if ((x->name == "vec2" || x->name == "vec3") && !user_names.count(x->name)) return x->name;
            if ((x->name == "dot" || x->name == "length" || x->name == "dist") && !user_names.count(x->name)) return "f32";
            if ((x->name == "normalize" || x->name == "cross") && !user_names.count(x->name) && !x->args.empty()) return infer(*x->args[0]);
            auto f = funcs.find(x->name);
            if (f != funcs.end() && f->second->ret) return tag(f->second->ret.get());
            // the console's own words (asked only by shader_wrap32, see `wide`)
            if (wide && !user_names.count(x->name)) {
                static const std::unordered_set<std::string> f32s = {"sin", "cos", "tan", "atan", "atan2", "sqrt", "exp", "log", "pow", "floor", "ceil", "round", "fract",
                                                                    "mix", "noise", "perlin", "layers", "dither", "vox_clear", "vox_glow", "vox_glow_sky",
                                                                    "vox_glow_lamp", "vox_depth", "vox_dist"};
                static const std::unordered_set<std::string> i64s = {"hash", "hills", "hills3", "bits", "low_bit", "pget", "sget", "frame", "lit", "deep", "vox_top", "vox_run", "vox_paint", "vox_home"};
                if (f32s.count(x->name)) return "f32";
                if (i64s.count(x->name)) return "i64";
                if ((x->name == "min" || x->name == "max" || x->name == "clamp" || x->name == "abs") && !x->args.empty()) return infer(*x->args[0]);
            }
            return "";
        }
        if (auto* x = ast_as<const BinExpr*>(&e)) {
            if (wide)
                switch (x->op) {
                case BinExpr::Op::Eq: case BinExpr::Op::Neq: case BinExpr::Op::Lt: case BinExpr::Op::Le: case BinExpr::Op::Gt: case BinExpr::Op::Ge:
                case BinExpr::Op::LAnd: case BinExpr::Op::LOr: return "bool";
                default: break;
                }
            const std::string l = infer(*x->lhs), r = infer(*x->rhs);
            if (dim(l)) return l;
            if (dim(r)) return r;
            return (wide && l.empty()) ? r : l;
        }
        if (auto* x = ast_as<const UnaryExpr*>(&e)) return infer(*x->operand);
        if (auto* x = ast_as<const TernaryExpr*>(&e)) return infer(*x->then_e);
        if (auto* x = ast_as<const CastExpr*>(&e)) return tag(x->to.get());
        if (auto* x = ast_as<const StructLit*>(&e)) return x->type_name;
        if (auto* x = ast_as<const AssignExpr*>(&e)) return infer(*x->target);
        if (auto* x = ast_as<const IndexExpr*>(&e)) {
            if (auto* id = ast_as<const Ident*>(x->base.get())) {
                auto g = globals.find(id->name);
                if (g != globals.end() && g->second->ty && g->second->ty->elem) return tag(g->second->ty->elem.get());
            }
        }
        return "";
    }

    // ---- the rewrite of one function ----
    std::map<std::string, std::string> aliases;   // local slice name -> grid global, within the function being rewritten

    void rewrite_function(FuncDecl& fn) {
        aliases.clear();
        { auto sp = seed.find(fn.name); if (sp != seed.end()) aliases[sp->second.first] = sp->second.second; }
        walk_block(fn.body,
            [&](Stmt& s) {
                // `let w: u8[] = world[..];` makes w another name for the grid: `w[x, y, z]` works on the slice. (Every index of a big global
                // array is charged its whole size, a slice is charged once, so game code that touches many cells takes the slice first.)
                if (auto* l = ast_as<LetStmt*>(&s))
                    if (auto* v = ast_as<ViewExpr*>(l->init.get()))
                        if (!v->lo && !v->hi)
                            if (auto* b = ast_as<Ident*>(v->base.get())) {
                                auto g = globals.find(b->name);
                                if (g != globals.end() && !g->second->grid.empty()) aliases[l->name] = b->name;
                            }
            },
            [&](ExprPtr& slot) { rewrite_expr(slot); });
        // lets: types by walking again in order (the init expressions are rewritten now, so their tags are right)
    }

    void note_lets(Block& b) {
        for (StmtPtr& sp : b.stmts) {
            if (!sp) continue;
            if (auto* l = ast_as<LetStmt*>(sp.get())) {
                std::string t = l->ty && !l->ty->is_void() ? tag(l->ty.get()) : (l->init ? infer(*l->init) : "");
                locals[l->name] = t;
            }
            if (auto* fs = ast_as<ForStmt*>(sp.get()))
                if (fs->init) locals[fs->init->name] = fs->init->ty && !fs->init->ty->is_void() ? tag(fs->init->ty.get()) : "i64";
            each_stmt(*sp, [](ExprPtr&) {}, [&](Block& nb) { note_lets(nb); });
        }
    }

    ExprPtr make_vec_call(const std::string& fnname, ExprPtr a, ExprPtr b, Loc l) {
        std::vector<ExprPtr> args;
        args.push_back(std::move(a));
        if (b) args.push_back(std::move(b));
        return call(fnname, std::move(args), l);
    }

    const char* op_name(BinExpr::Op op) {
        switch (op) {
        case BinExpr::Op::Add: return "add";
        case BinExpr::Op::Sub: return "sub";
        case BinExpr::Op::Mul: return "mul";
        case BinExpr::Op::Div: return "div";
        default: return nullptr;
        }
    }

    // the helper for `lt op rt`, or "" when neither side is a vector
    std::string vec_helper(BinExpr::Op op, const std::string& lt, const std::string& rt) {
        const int dl = dim(lt), dr = dim(rt);
        if (!dl && !dr) return "";
        const char* n = op_name(op);
        if (!n) return "";
        const int d = dl ? dl : dr;
        const std::string p = "ember_v" + std::to_string(d);
        if (dl && dr) return dl == dr ? p + n : "";
        if (dl) return (op == BinExpr::Op::Mul || op == BinExpr::Op::Div) ? p + n + "s" : "";
        return op == BinExpr::Op::Mul ? p + "smul" : "";   // scalar * vector
    }

    std::string grid_name(const std::string& n, bool set) { return std::string(set ? "ember_grid_set_" : "ember_grid_get_") + n; }

    const GlobalDecl* grid_of(const Expr& base) {
        auto* id = ast_as<const Ident*>(&base);
        if (!id) return nullptr;
        auto al = aliases.find(id->name);
        auto g = globals.find(al != aliases.end() ? al->second : id->name);
        return g != globals.end() ? g->second : nullptr;
    }

    // `grid[a, b, c]` as a read: returns the call, or null (error recorded)
    ExprPtr grid_read(IndexExpr& ix) {
        const GlobalDecl* g = grid_of(*ix.base);
        if (!g || g->grid.empty()) {
            refuse(ix.loc, "an index with commas is for an array marked with `@grid(w, h)`; this one is not");
            return nullptr;
        }
        if (ix.more.size() + 1 != g->grid.size()) {
            std::string sides;
            for (size_t i = 0; i < g->grid.size(); ++i) sides += (i ? ", " : "") + std::to_string(g->grid[i]);
            refuse(ix.loc, "`" + g->name + "` is marked @grid(" + sides + "): it has " + std::to_string(g->grid.size()) + " side" +
                            (g->grid.size() == 1 ? "" : "s") + ", but this index has " + std::to_string(ix.more.size() + 1));
            return nullptr;
        }
        std::vector<ExprPtr> a;
        const bool via_slice = aliases.count(static_cast<const Ident&>(*ix.base).name) != 0;
        if (via_slice) a.push_back(std::move(ix.base));
        a.push_back(std::move(ix.index));
        for (auto& m : ix.more) a.push_back(std::move(m));
        ix.more.clear();
        return call(via_slice ? "ember_grid_gets_" + g->name : grid_name(g->name, false), std::move(a), ix.loc);
    }

    void rewrite_expr(ExprPtr& slot) {
        Expr& e = *slot;
        // grids
        if (auto* ix = ast_as<IndexExpr*>(&e)) {
            if (g_fillers)
                if (auto* id = ast_as<Ident*>(ix->base.get())) {
                    auto fi = g_fillers->find(id->name);
                    if (fi != g_fillers->end() && !locals.count(id->name) && !globals.count(id->name)) {
                        if (ix->more.size() != 1) {
                            refuse(ix->loc, "`" + id->name + "` is a grid filled by a shader: read a cell with `" + id->name + "[x, y]`");
                            return;
                        }
                        std::vector<ExprPtr> a;
                        const Loc l = ix->loc;
                        auto k = std::make_unique<IntLit>(); k->v = fi->second.first; k->loc = l;
                        a.push_back(std::move(k));
                        a.push_back(std::move(ix->index));
                        a.push_back(std::move(ix->more[0]));
                        slot = call(fi->second.second ? "__gget_f" : "__gget_i", std::move(a), l);
                        return;
                    }
                }
            if (!ix->more.empty()) { if (auto c = grid_read(*ix)) slot = std::move(c); }
            return;
        }
        if (auto* as = ast_as<AssignExpr*>(&e)) {
            // grid[x, y] = v  and  grid[x, y] += v
            if (auto* c = ast_as<CallExpr*>(as->target.get())) {
                const bool sl = c->name.rfind("ember_grid_gets_", 0) == 0;
                if (sl || c->name.rfind("ember_grid_get_", 0) == 0) {
                    const std::string nm = c->name.substr(sl ? 16 : 15);
                    std::vector<ExprPtr> args;
                    ExprPtr value = std::move(as->value);
                    if (as->compound) {
                        std::vector<ExprPtr> again;
                        for (auto& a : c->args) {
                            auto cl = clone_simple(*a);
                            if (!cl) { refuse(as->loc, "`" + nm + "[...] " + "+=` repeats the position: write `" + nm + "[x, y] = " + nm + "[x, y] + 1` with simple names"); return; }
                            again.push_back(std::move(cl));
                        }
                        auto rd = call(c->name, std::move(again), c->loc);
                        auto b = std::make_unique<BinExpr>();
                        b->op = *as->compound; b->lhs = std::move(rd); b->rhs = std::move(value); b->loc = as->loc;
                        value = std::move(b);
                        rewrite_expr(value);
                    }
                    for (auto& a : c->args) args.push_back(std::move(a));
                    args.push_back(std::move(value));
                    slot = call(sl ? "ember_grid_sets_" + nm : grid_name(nm, true), std::move(args), as->loc);
                    return;
                }
            }
            // a += b on vectors
            if (as->compound && vec_on) {
                const std::string lt = infer(*as->target), rt = infer(*as->value);
                const std::string h = vec_helper(*as->compound, lt, rt);
                if (!h.empty()) {
                    auto cl = clone_simple(*as->target);
                    if (!cl) { refuse(as->loc, "write `a = a + b` for this vector assignment: the left side is too complicated for `+=`"); return; }
                    as->value = make_vec_call(h, std::move(cl), std::move(as->value), as->loc);
                    as->compound.reset();
                }
            }
            return;
        }
        if (!vec_on) return;
        if (auto* b = ast_as<BinExpr*>(&e)) {
            const std::string lt = infer(*b->lhs), rt = infer(*b->rhs);
            const std::string h = vec_helper(b->op, lt, rt);
            if (!h.empty()) { slot = make_vec_call(h, std::move(b->lhs), std::move(b->rhs), b->loc); return; }
            if ((dim(lt) || dim(rt)) && b->op != BinExpr::Op::LAnd && b->op != BinExpr::Op::LOr)
                refuse(b->loc, "this operator is not defined for " + lt + " and " + rt + (dim(lt) ? "" : "") + ": + - * / work on vectors, and * / with a number");
            return;
        }
        if (auto* u = ast_as<UnaryExpr*>(&e)) {
            const int d = u->op == UnaryExpr::Op::Neg ? dim(infer(*u->operand)) : 0;   // (asked before the operand is handed on: the order of a call's arguments is the compiler's)
            if (d) slot = make_vec_call("ember_v" + std::to_string(d) + "neg", std::move(u->operand), nullptr, u->loc);
            return;
        }
        if (auto* c = ast_as<CallExpr*>(&e)) {
            if (c->receiver || !c->module_alias.empty()) return;
            const std::string& n = c->name;
            if ((n == "vec2" || n == "vec3") && !user_names.count(n)) { c->name = "ember_" + n; return; }
            if (user_names.count(n)) return;
            if (n == "dot" || n == "dist") {
                if (c->args.size() != 2) return;
                const int d = dim(infer(*c->args[0]));
                if (!d) return;
                if (n == "dot") { c->name = "ember_dot" + std::to_string(d); return; }
                // dist(a, b) = length(a - b)
                auto sub = make_vec_call("ember_v" + std::to_string(d) + "sub", std::move(c->args[0]), std::move(c->args[1]), c->loc);
                slot = make_vec_call("ember_len" + std::to_string(d), std::move(sub), nullptr, c->loc);
                return;
            }
            if ((n == "length" || n == "normalize") && c->args.size() == 1) {
                const int d = dim(infer(*c->args[0]));
                if (d) c->name = std::string(n == "length" ? "ember_len" : "ember_norm") + std::to_string(d);
                return;
            }
            if (n == "cross" && c->args.size() == 2) { c->name = "ember_cross3"; return; }
        }
    }

    // ---- struct values in the places the language allows only a variable: `f(s.at)` and `g().x` get a variable made for them ----
    int hoist_n = 0;
    static bool is_struct_ty(const Type* t) { return t && !t->struct_name.empty() && !t->is_slice && t->array_len == 0; }
    void hoist_block(Block& b) {
        for (size_t i = 0; i < b.stmts.size(); ++i) {
            if (!b.stmts[i]) continue;
            Stmt& st = *b.stmts[i];
            std::vector<StmtPtr> pending;
            auto make_let = [&](ExprPtr& slot, const Type* ty) {
                auto l = std::make_unique<LetStmt>();
                l->name = "ember_h" + std::to_string(hoist_n++);
                l->ty = std::make_shared<Type>(*ty);
                l->loc = slot->loc;
                l->is_auto = false;
                l->is_const = true;
                l->init = std::move(slot);
                slot = ident(l->name, l->loc);
                pending.push_back(std::move(l));
            };
            const bool loop = ast_as<WhileStmt*>(&st) || ast_as<DoWhileStmt*>(&st) || ast_as<ForStmt*>(&st);
            each_stmt(st,
                [&](ExprPtr& root) {
                    if (loop) return;   // a loop's condition runs every turn: a variable made before it would go stale (sema says what to write)
                    walk_slot(root, [&](ExprPtr& slot) {
                        if (auto* c = ast_as<CallExpr*>(slot.get())) {
                            auto fi = funcs.find(c->name);
                            if (fi == funcs.end() || c->receiver) return;
                            for (size_t j = 0; j < c->args.size() && j < fi->second->params.size(); ++j) {
                                const Type* pt = fi->second->params[j].ty.get();
                                if (!is_struct_ty(pt)) continue;
                                Expr* a = c->args[j].get();
                                if (ast_as<FieldExpr*>(a) || ast_as<IndexExpr*>(a)) make_let(c->args[j], pt);
                            }
                        } else if (auto* f = ast_as<FieldExpr*>(slot.get())) {
                            if (auto* bc = ast_as<CallExpr*>(f->base.get())) {
                                auto fi = funcs.find(bc->name);
                                if (fi != funcs.end() && is_struct_ty(fi->second->ret.get())) make_let(f->base, fi->second->ret.get());
                            }
                        } else if (auto* sl = ast_as<StructLit*>(slot.get())) {
                            auto sd = structs.find(sl->type_name);
                            if (sd == structs.end()) return;
                            for (auto& fld : sl->fields)
                                for (const FieldDecl& fd : sd->second->fields)
                                    if (fd.name == fld.first && is_struct_ty(fd.ty.get()) && !ast_as<Ident*>(fld.second.get()) &&
                                        !ast_as<StructLit*>(fld.second.get()))
                                        make_let(fld.second, fd.ty.get());
                        }
                    });
                },
                [&](Block& nb) { hoist_block(nb); });
            if (!pending.empty()) {
                const size_t n = pending.size();
                b.stmts.insert(b.stmts.begin() + long(i), std::make_move_iterator(pending.begin()), std::make_move_iterator(pending.end()));
                i += n;
            }
        }
    }

    // ---- grid-typed parameters: a copy of the function for each grid it is called with ----
    ExprPtr unused;
    std::map<std::string, std::pair<std::string, std::string>> seed;   // a copy made for a slice: its function name -> (parameter, grid)

    // every call in a function, with the slice aliases (`let w: u8[] = grid[..];`) known at that point
    template <class F> void scan_calls(FuncDecl& f, F fn) {
        std::map<std::string, std::string> al;
        auto sp = seed.find(f.name);
        if (sp != seed.end()) al[sp->second.first] = sp->second.second;
        walk_block(f.body,
            [&](Stmt& st) {
                if (auto* l = ast_as<LetStmt*>(&st))
                    if (auto* v = ast_as<ViewExpr*>(l->init.get()))
                        if (!v->lo && !v->hi)
                            if (auto* b = ast_as<Ident*>(v->base.get())) {
                                auto g = globals.find(b->name);
                                if (g != globals.end() && !g->second->grid.empty()) al[l->name] = b->name;
                            }
            },
            [&](ExprPtr& slot) {
                auto* c = ast_as<CallExpr*>(slot.get());
                if (!c || c->receiver || !c->module_alias.empty()) return;
                fn(c, al);
            });
    }

    // does the function index this parameter with commas, `p[x, y, z]`? Only those parameters are grids. Asked for every call with a slice
    // parameter, answered once per parameter until the program changes (reindex)
    std::map<std::pair<const FuncDecl*, std::string>, bool> grid_params;
    bool grid_param(const FuncDecl& f, const std::string& pname) {
        const auto at = grid_params.find({&f, pname});
        if (at != grid_params.end()) return at->second;
        bool yes = false;
        walk_block(const_cast<FuncDecl&>(f).body, [](Stmt&) {}, [&](ExprPtr& sl) {
            if (auto* ix = ast_as<IndexExpr*>(sl.get()))
                if (!ix->more.empty())
                    if (auto* b = ast_as<Ident*>(ix->base.get())) if (b->name == pname) yes = true;
        });
        grid_params[{&f, pname}] = yes;
        return yes;
    }

    bool specialise() {
        Program pristine;
        std::set<std::string> pristine_taken;   // functions whose body has been moved out of it
        bool have_pristine = false;
        // a function with a `u8[]` parameter is a candidate: find call sites with a grid global in that place
        for (int round = 0; round < 64; ++round) {
            reindex();
            struct Need { std::string fn; size_t pi; std::string grid; bool slice; };
            std::vector<Need> needs;
            std::set<std::string> seen;
            // only a call of a function that takes a grid can need a copy: without such a function there is nothing to look for
            bool takes_grid = false;
            for (const FuncDecl& f : prog.funcs)
                if (!takes_grid && !seed.count(f.name))
                    for (const Param& p : f.params) takes_grid = takes_grid || (p.ty && p.ty->is_slice && grid_param(f, p.name));
            for (FuncDecl& f : prog.funcs) {
                if (!takes_grid) break;
                scan_calls(f, [&](CallExpr* c, const std::map<std::string, std::string>& al) {
                    auto fi = funcs.find(c->name);
                    if (fi == funcs.end()) return;
                    const FuncDecl& callee = *fi->second;
                    if (seed.count(callee.name)) return;   // already a copy for a slice
                    for (size_t i = 0; i < c->args.size() && i < callee.params.size(); ++i) {
                        const Type* pt = callee.params[i].ty.get();
                        if (!pt || !pt->is_slice || !grid_param(callee, callee.params[i].name)) continue;
                        auto* id = ast_as<Ident*>(c->args[i].get());
                        if (!id) continue;
                        std::string grid;
                        bool slice = false;
                        auto a = al.find(id->name);
                        if (a != al.end()) { grid = a->second; slice = true; }
                        else {
                            auto gi = globals.find(id->name);
                            if (gi == globals.end() || gi->second->grid.empty()) continue;
                            grid = id->name;
                        }
                        const std::string key = c->name + "/" + std::to_string(i) + "/" + grid + (slice ? "s" : "");
                        if (seen.insert(key).second) needs.push_back({c->name, i, grid, slice});
                    }
                });
            }
            if (needs.empty()) {
                // a function that was copied for a grid and is called nowhere any more is dropped (its `grid[x, y]` has no grid in it)
                std::set<std::string> gone;
                for (const FuncDecl& f : prog.funcs) {
                    const size_t k = f.name.find("__");
                    if (k == std::string::npos || k == 0) continue;
                    const std::string orig = f.name.substr(0, k);
                    if (funcs.count(orig)) {
                        bool takes_slice = false;
                        for (const Param& p : funcs[orig]->params) takes_slice = takes_slice || (p.ty && p.ty->is_slice);
                        if (takes_slice) gone.insert(orig);
                    }
                }
                if (!gone.empty())   // (the walk over the whole program only when there is such a function)
                    for (FuncDecl& f : prog.funcs)
                        walk_block(f.body, [](Stmt&) {}, [&](ExprPtr& sl) { if (auto* c = ast_as<CallExpr*>(sl.get())) gone.erase(c->name); });
                if (!gone.empty()) {
                    prog.funcs.erase(std::remove_if(prog.funcs.begin(), prog.funcs.end(), [&](const FuncDecl& f) { return gone.count(f.name) != 0; }), prog.funcs.end());
                    reindex();
                }
                return true;
            }
            for (const Need& n : needs) {
                const std::string nn = n.fn + "__" + n.grid + (n.slice ? "_s" : "");
                if (funcs.count(nn)) continue;
                // the pristine copy comes from a second parse of the cart's own text (one for all the copies, until the same function is wanted again)
                if (!have_pristine || pristine_taken.count(n.fn)) {
                    LexResult lr = tokenize(src, "<cart>");
                    if (!lr.ok) { refuse({1, 1}, "internal: the cart did not lex a second time"); return false; }
                    ParseResult pr = parse(std::move(lr.toks));
                    if (!pr.ok) { refuse({1, 1}, "internal: the cart did not parse a second time"); return false; }
                    pristine = std::move(pr.program);
                    pristine_taken.clear();
                    have_pristine = true;
                }
                FuncDecl* src_fn = nullptr;
                for (FuncDecl& f : pristine.funcs) if (f.name == n.fn) src_fn = &f;
                if (!src_fn) {
                    refuse(funcs[n.fn]->loc, "`" + n.fn + "` takes a grid and another array: a function can take one grid argument for now");
                    return false;
                }
                FuncDecl copy = std::move(*src_fn);
                pristine_taken.insert(n.fn);
                copy.name = nn;
                const std::string pname = copy.params[n.pi].name;
                if (n.slice) seed[nn] = {pname, n.grid};      // the copy keeps its slice parameter; `p[x, y, z]` in it works on that slice
                else {
                    copy.params.erase(copy.params.begin() + long(n.pi));
                    walk_block(copy.body, [](Stmt&) {}, [&](ExprPtr& sl) {
                        if (auto* id = ast_as<Ident*>(sl.get()))
                            if (id->name == pname) id->name = n.grid;
                    });
                }
                prog.funcs.push_back(std::move(copy));
                reindex();
            }
            // the call sites now name the copies (and drop the grid argument, for a global)
            reindex();
            for (FuncDecl& f : prog.funcs) {
                scan_calls(f, [&](CallExpr* c, const std::map<std::string, std::string>& al) {
                    auto fi = funcs.find(c->name);
                    if (fi == funcs.end()) return;
                    const FuncDecl& callee = *fi->second;
                    if (seed.count(callee.name)) return;   // already a copy for a slice
                    for (size_t i = 0; i < c->args.size() && i < callee.params.size(); ++i) {
                        const Type* pt = callee.params[i].ty.get();
                        if (!pt || !pt->is_slice || !grid_param(callee, callee.params[i].name)) continue;
                        auto* id = ast_as<Ident*>(c->args[i].get());
                        if (!id) continue;
                        auto a = al.find(id->name);
                        if (a != al.end()) {
                            const std::string nn = c->name + "__" + a->second + "_s";
                            if (!funcs.count(nn)) continue;
                            c->name = nn;
                            return;
                        }
                        auto gi = globals.find(id->name);
                        if (gi == globals.end() || gi->second->grid.empty()) continue;
                        if (!funcs.count(c->name + "__" + id->name)) continue;
                        c->name = c->name + "__" + id->name;
                        c->args.erase(c->args.begin() + long(i));
                        return;
                    }
                });
            }
        }
        refuse({1, 1}, "a grid is passed through more than 64 functions");
        return false;
    }
};

std::string elem_name(const Type* t) {
    if (!t || !t->elem) return "";
    switch (t->elem->prim) {
    case Prim::U8: return "u8"; case Prim::U16: return "u16"; case Prim::U32: return "u32"; case Prim::U64: return "u64";
    case Prim::I8: return "i8"; case Prim::I16: return "i16"; case Prim::I32: return "i32"; case Prim::I64: return "i64";
    case Prim::F32: return "f32"; case Prim::F64: return "f64"; case Prim::Bool: return "bool";
    default: return "";
    }
}

// The type rewrite below asks for the type of every node's children again, which is quadratic on a long chain such as
// `x + x*0.5f + ... ` with thousands of terms. The sema refuses nesting past this depth anyway, so refuse it here first, before the pass.
constexpr int kPrepMaxDepth = 3000;

// What the program names, found in the same ONE walk over every function (the pre-pass used to walk the whole program once for each of these
// questions): whether `vox` appears as a name, and every call that is a plain call by name (no receiver, no module alias).
// It also says of each function whether the vector rewrite has anything to do in it (`touches`). That rewrite asks for the type of both sides of every operator; a big game has a
// thousand functions of whole numbers and a few dozen with vectors. A function touches them when it names a value, a parameter or a function with a struct in its type, reads a field,
// builds a struct, indexes with commas or uses a vector word; in any other the rewrite, the notes about its `let`s and the hoisting of struct values all do nothing. When in doubt: true.
struct Census {
    bool vox_ident = false;
    std::unordered_set<std::string> plain_calls;
    bool touches = false;
    std::unordered_set<std::string> hot;          // the names that bring a struct or a vector with them
    uint64_t hot_len[256] = {};                   // by first letter: the lengths among them (most names of a program are none of them, and are not looked up)
    bool calls(const char* n) const { return plain_calls.count(n) != 0; }
    void add_hot(const std::string& n) { if (!n.empty() && hot.insert(n).second) hot_len[static_cast<unsigned char>(n[0])] |= uint64_t(1) << (n.size() & 63); }
    bool is_hot(const std::string& n) const { return !n.empty() && ((hot_len[static_cast<unsigned char>(n[0])] >> (n.size() & 63)) & 1) != 0 && hot.count(n) != 0; }
};
bool has_struct(const Type* t) {
    for (; t; t = t->elem.get()) if (!t->struct_name.empty()) return true;
    return false;
}
bool struct_in_signature(const FuncDecl& f) {
    if (has_struct(f.ret.get())) return true;
    for (const Param& p : f.params) if (has_struct(p.ty.get())) return true;
    return false;
}
bool too_deep_block(Block& b, int d, Census& c);
bool too_deep_expr(ExprPtr& p, int d, Census& c) {
    if (d > kPrepMaxDepth) return true;
    if (auto* id = ast_as<Ident*>(p.get())) { if (id->name == "vox") c.vox_ident = true; if (!c.touches && c.is_hot(id->name)) c.touches = true; return false; }
    if (auto* ce = ast_as<CallExpr*>(p.get())) {
        const bool plain = !ce->receiver && ce->module_alias.empty();
        if (plain) c.plain_calls.insert(ce->name);
        if (!plain || c.is_hot(ce->name)) c.touches = true;
    }
    if (!c.touches) {
        if (ast_as<FieldExpr*>(p.get()) || ast_as<StructLit*>(p.get()) || ast_as<NewExpr*>(p.get()) || ast_as<DerefExpr*>(p.get())) c.touches = true;
        else if (auto* ix = ast_as<IndexExpr*>(p.get())) c.touches = !ix->more.empty();
        else if (auto* ca = ast_as<CastExpr*>(p.get())) c.touches = has_struct(ca->to.get());
    }
    bool deep = false;
    each_child(*p, [&](ExprPtr& x) { if (!deep && too_deep_expr(x, d + 1, c)) deep = true; });
    return deep;
}
bool too_deep_block(Block& b, int d, Census& c) {
    if (d > kPrepMaxDepth) return true;
    for (StmtPtr& sp : b.stmts) {
        if (!sp) continue;
        bool deep = false;
        if (auto* l = ast_as<LetStmt*>(sp.get())) c.touches = c.touches || has_struct(l->ty.get());
        else if (auto* fs = ast_as<ForStmt*>(sp.get())) c.touches = c.touches || (fs->init && has_struct(fs->init->ty.get()));
        each_stmt(*sp, [&](ExprPtr& p) { if (!deep && too_deep_expr(p, d + 1, c)) deep = true; },
                  [&](Block& nb) { if (!deep && too_deep_block(nb, d + 1, c)) deep = true; });
        if (deep) return true;
    }
    return false;
}

// ---- the console's block world in a shader ----
// `vox` is a grid with no array of its own: `vox[x, y, z]` is the block id at that cell (0 for air and for outside the world), the same
// number `vox_get` gives. `walk(vox, from, dir, reach)` is the console's own ray walk (a native on both sides: the GPU and the CPU), and
// `vox_paint(h)`, `vox_glow(h)` ... are small functions over the cart's own `Hit`, written here as Ember so they follow its fields.
const char* const kVoxCalls[] = {"vox_walk", "vox_see", "vox_behind", "vox_paint", "vox_glow", "vox_glow_sky", "vox_glow_lamp", "vox_kind", "vox_skin", "vox_skin_light", "vox_sunlit", "vox_clear", "vox_light3", "vox_depth", "vox_eye", "vox_ray", "vox_pos", "vox_dist", "vox_top", "vox_run", "vox_home"};

bool vox_used(Program& prog, const std::unordered_set<std::string>& user_names, const Census& census) {
    for (const GlobalDecl& g : prog.globals) if (g.name == "vox") return false;   // the cart has its own `vox`
    if (census.vox_ident) return true;
    for (const char* n : kVoxCalls) if (census.calls(n) && !user_names.count(n)) return true;
    return false;
}

const char* int_name(Prim p) {
    switch (p) {
    case Prim::I8: return "i8"; case Prim::I16: return "i16"; case Prim::I32: return "i32"; case Prim::I64: return "i64";
    case Prim::U8: return "u8"; case Prim::U16: return "u16"; case Prim::U32: return "u32"; case Prim::U64: return "u64";
    default: return nullptr;
    }
}

// The text of the block-world helpers. Fills `errs` when the cart's own Hit or View cannot be used.
// A float literal of the prelude, written so that it is an f32 wherever the text is checked: the console's own helpers are type-checked even in a cart whose shaders never reach
// them, and there a bare `0.5` would be an f64. `71.5` becomes `(715 as f32 / 10 as f32)`.
std::string f32_literals(const std::string& in) {
    std::string out;
    size_t i = 0;
    while (i < in.size()) {
        const char c = in[i];
        const bool start = std::isdigit(static_cast<unsigned char>(c)) && (i == 0 || !(std::isalnum(static_cast<unsigned char>(in[i - 1])) || in[i - 1] == '_' || in[i - 1] == '.'));
        if (!start) { out += c; ++i; continue; }
        size_t j = i;
        while (j < in.size() && std::isdigit(static_cast<unsigned char>(in[j]))) ++j;
        if (j + 1 < in.size() && in[j] == '.' && std::isdigit(static_cast<unsigned char>(in[j + 1]))) {
            size_t k = j + 1;
            while (k < in.size() && std::isdigit(static_cast<unsigned char>(in[k]))) ++k;
            const std::string whole = in.substr(i, j - i), frac = in.substr(j + 1, k - j - 1);
            out += "(" + whole + frac + " as f32 / 1" + std::string(frac.size(), '0') + " as f32)";
            i = k;
        } else {
            out += in.substr(i, j - i);
            i = j;
        }
    }
    return out;
}

std::string vox_prelude(Program& prog, const std::unordered_set<std::string>& user_names, bool vec_on, std::vector<ShaderDiag>& errs, Loc where, const Census& census) {
    std::string t;
    auto have = [&](const char* n) { return user_names.count(n) != 0; };
    auto find_struct = [&](const char* n) -> const StructDecl* {
        for (const StructDecl& s : prog.structs) if (s.name == n) return &s;
        return nullptr;
    };
    if (!vec_on) {
        errs.push_back({where.line, where.col, "`vox` needs the console's `vec3`, but this cart defines its own `vec3` or `vec2`"});
        return t;
    }
    const StructDecl* hit = find_struct("Hit");
    const StructDecl* view = find_struct("View");
    // a cart with a far map (an `@far` function): its Hit has `land`, 1 for a hit on the far map (the default Hit gets it; a cart's own Hit may ask for it)
    bool has_far = false;
    for (const FuncDecl& f : prog.funcs) for (const Annotation& a : f.annotations) if (a.name == "far") has_far = true;
    if (!hit) t += has_far ? "struct Hit { id: i64; x: i64; y: i64; z: i64; far: f32; side: i64; u: f32; v: f32; at: vec3; out: vec3; land: i64; }\n"
                           : "struct Hit { id: i64; x: i64; y: i64; z: i64; far: f32; side: i64; u: f32; v: f32; at: vec3; out: vec3; }\n";
    const bool own_view = view != nullptr;
    if (!view) {
        t += "struct View { pos: vec3; front: vec3; right: vec3; up: vec3; zoom: f32; mid_x: f32; mid_y: f32; }\n";
        if (!have("view"))
            t += "fn view(pos: vec3, turn: f32, tilt: f32, wide: f32, w: f32, h: f32) -> View {\n"
                 "    let s: f32 = sin(turn); let c: f32 = cos(turn); let p: f32 = sin(tilt); let q: f32 = cos(tilt);\n"
                 "    let f: vec3 = vec3(s * q, p, c * q); let r: vec3 = vec3(c, 0.0, 0.0 - s); let u: vec3 = vec3(0.0 - s * p, q, 0.0 - c * p);\n"
                 "    return View { pos: pos, front: f, right: r, up: u, zoom: tan(wide * 0.00872665) / (w * 0.5), mid_x: w * 0.5, mid_y: h * 0.5 };\n"
                 "}\n";
        if (!have("ray"))
            t += "fn ray(e: View, x: f32, y: f32) -> vec3 {\n"
                 "    return normalize(e.front + e.right * ((x + 0.5 - e.mid_x) * e.zoom) + e.up * ((e.mid_y - y - 0.5) * e.zoom));\n"
                 "}\n";
    }
    // the cart's Hit: which fields it has decides what a hit carries
    std::vector<FieldDecl> hf;
    bool has_out = false, has_at = false, land_field = false;
    if (hit) {
        static const std::set<std::string> known = {"id", "x", "y", "z", "far", "side", "u", "v", "at", "out", "land", "farx", "panes", "pane"};
        for (const FieldDecl& f : hit->fields) {
            if (!known.count(f.name)) {
                errs.push_back({hit->loc.line, hit->loc.col, "`Hit` has a field `" + f.name + "`, which the console's walk does not fill: its fields are id, x, y, z, far, side, u, v, at, out, land, farx, panes and pane"});
                return t;
            }
            hf.push_back(f);
            if (f.name == "out") has_out = true;
            if (f.name == "at") has_at = true;
            if (f.name == "land") land_field = true;
        }
    } else {
        for (const char* n : {"id", "x", "y", "z", "far", "side", "u", "v", "at", "out"}) {
            FieldDecl f; f.name = n; hf.push_back(f);
        }
        if (has_far) { FieldDecl f; f.name = "land"; hf.push_back(f); }   // (the default Hit)
        has_out = has_at = true;
    }
    if (has_far && hit && !land_field) {
        errs.push_back({hit->loc.line, hit->loc.col, "a cart with an @far function needs the field `land: i64` in its `Hit` (1 for a hit on the far map)"});
        return t;
    }
    const bool land = land_field || (!hit && has_far);   // the walk gives `land`: lit by the open sky when it is 1
    auto fty = [&](const FieldDecl& f) -> std::string {
        if (!f.ty) return "i64";
        if (!f.ty->struct_name.empty()) return f.ty->struct_name;
        if (f.ty->prim == Prim::F32) return "f32";
        const char* n = int_name(f.ty->prim);
        return n ? n : "i64";
    };
    bool has_panes = false;   // the cart's Hit has a field `panes`: the hit behind glass or ice is placed and turned as the second pass says (the same as the chip's u_hitb)
    for (const FieldDecl& f : hf) if (f.name == "panes") has_panes = true;
    // ... which changes the text of a walk: the normal follows the direction at the end of the ray and the place is the one the pass handed over
    has_panes = has_panes || census.calls("vox_see") || census.calls("vox_behind");   // (the walk of vox_see is told the place and the way out of a look that went through a pane: the same on the chip, where u_hitb carries them)
    auto bent = [&](std::string s) {
        if (!has_panes) return s;
        auto rep = [&](const std::string& a, const std::string& b) { const size_t i = s.find(a); if (i != std::string::npos) s.replace(i, a.size(), b); };
        rep("    let tf: f32 = __vox_h(3);\n", "    let tf: f32 = __vox_h(3);\n    let mut dv: vec3 = dir;\n    let mut pt: vec3 = from + dir * tf;\n    if (__vox_hi(8) != 0) { dv = vec3(__vox_h(10), __vox_h(11), __vox_h(12)); pt = vec3(__vox_h(7), __vox_h(8), __vox_h(9)); }\n");
        rep("nrm = vec3(dir.x >= z ? m : o, z, z);", "nrm = vec3(dv.x >= z ? m : o, z, z);"); rep("nrm = vec3(z, z, dir.z >= z ? m : o);", "nrm = vec3(z, z, dv.z >= z ? m : o);");
        rep("let at: vec3 = from + dir * tf + nrm * eps;", "let at: vec3 = pt + nrm * eps;");
        return s;
    };
    auto lit = [&](bool hitcase) {
        std::string s = "Hit { ";
        bool first = true;
        for (const FieldDecl& f : hf) {
            std::string v;
            const std::string ty = hit ? fty(f) : (f.name == "far" || f.name == "u" || f.name == "v" ? "f32" : (f.name == "at" || f.name == "out" ? "vec3" : "i64"));
            auto asint = [&](const std::string& e) { return e + " as " + ty; };
            if (f.name == "id") v = hitcase ? asint("id") : "0 as " + ty;
            else if (f.name == "x") v = hitcase ? asint("__vox_hi(0)") : "0 as " + ty;
            else if (f.name == "y") v = hitcase ? asint("__vox_hi(1)") : "0 as " + ty;
            else if (f.name == "z") v = hitcase ? asint("__vox_hi(2)") : "0 as " + ty;
            else if (f.name == "land") v = hitcase ? asint("__vox_hi(6)") : "0 as " + ty;
            else if (f.name == "farx") v = hitcase ? asint("__vox_hi(7)") : "0 as " + ty;
            else if (f.name == "panes") v = asint("((__vox_hi(8) >> 10) & 3)");   // glass and ice (a walk of vox_see: console_vox_gpu.hpp WalkHit): how many clear blocks the ray went through, and the first one's pane word
            else if (f.name == "pane") v = asint("(__vox_hi(8) & 1073741823)");
            else if (f.name == "far") v = hitcase ? "__vox_h(3)" : "reach";
            else if (f.name == "side") v = hitcase ? asint("side") : "0 as " + ty;
            else if (f.name == "u") v = hitcase ? "__vox_h(5)" : "0.0";
            else if (f.name == "v") v = hitcase ? "__vox_h(6)" : "0.0";
            else if (f.name == "at") v = hitcase ? "at" : (has_panes ? "(__vox_hi(8) != 0 ? vec3(__vox_h(7), __vox_h(8), __vox_h(9)) : from)" : "from");   // (a miss behind a pane: where the look turned last; of ice, a block deep in it)
            else if (f.name == "out") v = hitcase ? "nrm" : (has_panes ? "(__vox_hi(8) != 0 ? vec3(__vox_h(10), __vox_h(11), __vox_h(12)) : up)" : "up");   // (a miss behind a pane: the direction the ray has at its end, for the sky)
            else v = hitcase ? "nrm" : "up";
            s += std::string(first ? "" : ", ") + f.name + ": " + v;
            first = false;
        }
        return s + " }";
    };
    if (!have("vox_walk"))
        t += bent(std::string("fn vox_walk(from: vec3, dir: vec3, reach: f32) -> Hit {\n"
             "    __vox_dir(dir.x, dir.y, dir.z);\n"
             "    __vox_from(from.x, from.y, from.z);\n"
             "    let z: f32 = 0.0;\n"
             "    let o: f32 = 1.0;\n"
             "    let m: f32 = -1.0;\n"
             "    let up: vec3 = vec3(z, o, z);\n"
             "    let id: i64 = __vox_walk(reach);\n"
             "    if (id == 0) { return " + lit(false) + "; }\n"
             "    let side: i64 = __vox_hi(3);\n"
             "    let tf: f32 = __vox_h(3);\n"
             "    let mut nrm: vec3 = up;\n"
             "    if (side == 3) { nrm = vec3(z, m, z); }\n"
             "    else if (side == 1) { nrm = vec3(dir.x >= z ? m : o, z, z); }\n"
             "    else if (side == 2) { nrm = vec3(z, z, dir.z >= z ? m : o); }\n"
             "    let eps: f32 = 0.002;\n"
             "    let at: vec3 = from + dir * tf + nrm * eps;\n"
             "    return " + lit(true) + ";\n"
             "}\n"));
    auto called = [&](const char* nm) { return census.calls(nm); };
    // vox_see is written only into a cart that calls it: the prelude's lines shift every other cart's `#line` numbers, and a shader that does not use it keeps its text byte for byte
    const bool see_called = census.calls("vox_see") || census.calls("vox_behind");
    if (see_called && !have("vox_see") && !have("vox_walk")) {
        if (g_shader_see_gpu && has_far)   // a world with a far map: the engine's walk finishes on the far map (the chip's pass, the processor's see_far); the hit says which: `land`
            t += bent(std::string("fn vox_see(x: f32, y: f32, reach: f32) -> Hit {\n"
                 "    let from: vec3 = vox_pos();\n"
                 "    let dir: vec3 = vox_ray(x, y);\n"
                 "    __vox_dir(dir.x, dir.y, dir.z);\n"
                 "    __vox_from(from.x, from.y, from.z);\n"
                 "    let z: f32 = 0.0;\n"
                 "    let o: f32 = 1.0;\n"
                 "    let m: f32 = -1.0;\n"
                 "    let up: vec3 = vec3(z, o, z);\n"
                 "    let id: i64 = __vox_seefar(x, y, reach);\n"
                 "    if (id == 0) { return " + lit(false) + "; }\n"
                 "    let side: i64 = __vox_hi(3);\n"
                 "    let tf: f32 = __vox_h(3);\n"
                 "    let mut nrm: vec3 = up;\n"
                 "    if (side == 3) { nrm = vec3(z, m, z); }\n"
                 "    else if (side == 1) { nrm = vec3(dir.x >= z ? m : o, z, z); }\n"
                 "    else if (side == 2) { nrm = vec3(z, z, dir.z >= z ? m : o); }\n"
                 "    let eps: f32 = 0.002; nrm = nrm * (1.0 - (__vox_hi(5) >> 8) as f32 * 0.002);\n"
                 "    let at: vec3 = from + dir * tf + nrm * eps;\n"
                 "    return " + lit(true) + ";\n"
                 "}\n"));
        else if (g_shader_see_gpu)
            t += "fn vox_see(x: f32, y: f32, reach: f32) -> Hit {\n"
                 "    let s: f32 = __vox_start(x, y);\n"
                 "    let z: f32 = 0.0;\n"
                 "    " + std::string(has_out ? "let mut h: Hit = vox_walk(vox_pos(), vox_ray(x, y), s < z ? z : reach); h.out = h.out * (1.0 - (__vox_hi(5) >> 8) as f32 * 0.002); return h;" : "return vox_walk(vox_pos(), vox_ray(x, y), s < z ? z : reach);") + "\n"   // (a face inside its cell, a slab's top, has a normal a little shorter than one: console_vox_gpu.hpp kInnerNormal)
                 "}\n";
        else   // the one program: the shader walks itself, as `walk(vox, ...)` does
            t += "fn vox_see(x: f32, y: f32, reach: f32) -> Hit {\n"
                 "    return vox_walk(vox_pos(), vox_ray(x, y), reach);\n"
                 "}\n";
    }
    if (census.calls("vox_behind") && !have("vox_behind"))   // what lies behind glass and ice: the same walk as vox_see (which bends the ray where it meets a clear block); the cart's Hit says how many panes and the first one's texel
        t += "fn vox_behind(x: f32, y: f32, reach: f32) -> Hit {\n"
             "    return vox_see(x, y, reach);\n"
             "}\n";
    if (!have("vox_paint"))
        t += "fn vox_paint(h: Hit) -> i64 {\n"
             "    if (h.id == 0) { return 0; }\n"
             "    __vox_uv(h.u, h.v);\n"
             "    __vox_far(h.far);\n"
             "    return __vox_paint(h.id as i64, h.side as i64);\n"
             "}\n";
    if (called("vox_skin") && !have("vox_skin"))
        t += std::string("fn vox_skin(h: Hit, calm: f32) -> i64 {\n")
             +             "    if (h.id == 0) { return 0; }\n" +
             std::string(land && has_at && has_out ?   // a cell of the far map is 4 x 4 blocks: the picture of the very block one looks at, so nothing shows where the near blocks end
             "    let mut u: f32 = h.u; let mut v: f32 = h.v; let mut x: i64 = h.x as i64; let mut y: i64 = h.y as i64; let mut z: i64 = h.z as i64;\n"
             "    if (h.land == 1) {\n"
             "        let p: vec3 = h.at - h.out * 0.01;\n"
             "        x = floor(p.x) as i64; z = floor(p.z) as i64; u = h.side == 1 ? fract(p.z) : fract(p.x);\n"
             "        if (h.side == 1 || h.side == 2) { y = floor(p.y) as i64; v = 1.0 - fract(p.y); } else { v = fract(p.z); }\n"
             "    }\n"
             "    __vox_uv(u, v);\n"
             "    __vox_far(h.far);\n"
             "    return __vox_skin(h.id as i64 | ((h.side as i64) << 8) | (y << 16), x + __vox_home(0), z + __vox_home(1), (calm * 1000.0 + 0.5) as i64);\n"
             "}\n" :
             "    __vox_uv(h.u, h.v);\n"
             "    __vox_far(h.far);\n"
             "    return __vox_skin(h.id as i64 | ((h.side as i64) << 8) | ((h.y as i64) << 16), h.x as i64 + __vox_home(0), h.z as i64 + __vox_home(1), (calm * 1000.0 + 0.5) as i64);\n"
             "}\n");
    if ((called("vox_skin") || called("vox_skin_light")) && !have("vox_skin_light"))   // also for a cart's own table of skin bytes (vox_skin's format)
        t += "fn vox_skin_light(s: i64) -> f32 {\n"
             "    return ((8 + ((s >> 4) & 7)) << ((s >> 7) & 1)) as f32 * 0.0625;\n"
             "}\n";
    if (called("vox_sunlit") && !have("vox_sunlit")) t += "fn vox_sunlit(h: Hit) -> f32 { __vox_sunn(h.out.x, h.out.y, h.out.z); return __vox_sunlit(h.at.x, h.at.y, h.at.z); }\n";
    if (!have("vox_kind")) t += "fn vox_kind(h: Hit) -> i64 { return __vox_kind(h.id as i64); }\n";
    if (!have("vox_depth"))
        t += "fn vox_depth(h: Hit) -> f32 { return h.far * (__vox_dirc(0) * __vox_cam(3) + __vox_dirc(1) * __vox_cam(4) + __vox_dirc(2) * __vox_cam(5)); }\n";   // view depth: along the look axis, of the last walk
    if (has_out) {
        t += "fn ember_voxcs(h: Hit) -> i64 {\n"
             "    let k: i64 = h.side == 4 ? 0 : 1;\n"   // a cross (side 4): the light of its own cell, not of the one in front
             "    return (h.x as i64 + h.out.x as i64 * k + 1) | ((h.y as i64 + h.out.y as i64 * k + 1) << 9) | ((h.z as i64 + h.out.z as i64 * k + 1) << 18) | ((h.side as i64) << 27);\n"
             "}\n";
        // a hit on the far map (land == 1) has no cells to read: it is lit by the open sky, no lamp, no corner shade
        // (the text of a cart without a far map stays byte for byte: the guard has no line of its own)
        const std::string lg = land ? "if (h.land == 1) { return 1.0; } " : "", lz = land ? "if (h.land == 1) { return 0.0; } " : "";
        if (!have("vox_glow_sky")) t += "fn vox_glow_sky(h: Hit) -> f32 { " + lg + "__vox_uv(h.u, h.v); return __vox_sky(ember_voxcs(h)); }\n";
        if (!have("vox_glow_lamp")) t += "fn vox_glow_lamp(h: Hit) -> f32 { " + lz + "__vox_uv(h.u, h.v); return __vox_lamp(ember_voxcs(h)); }\n";
        if (!have("vox_glow")) t += "fn vox_glow(h: Hit) -> f32 { " + lg + "__vox_uv(h.u, h.v); return max(__vox_sky(ember_voxcs(h)), __vox_lamp(ember_voxcs(h))); }\n";
    }
    if (!have("vox_clear"))
        t += "fn vox_clear(p: vec3, d: vec3, reach: f32) -> f32 {\n"
             "    __vox_cfrom(p.x, p.y, p.z);\n"
             "    __vox_cdir(d.x, d.y, d.z);\n"
             "    return __vox_clear(reach);\n"
             "}\n";
    if (has_out && !have("vox_light3"))
        t += "fn vox_light3(h: Hit, soft1: i64, soft2: i64) -> vec3 {\n"
             + std::string(land ? "    if (h.land == 1) { return vec3(1.0, 0.0, 0.0); }\n" : "") +
             "    __vox_uv(h.u, h.v);\n"
             "    __vox_l3(ember_voxcs(h), soft1, soft2);\n"
             "    return vec3(__vox_l(0), __vox_l(1), __vox_l(2));\n"
             "}\n";
    if (!have("vox_pos")) t += "fn vox_pos() -> vec3 { return vec3(__vox_cam(0), __vox_cam(1), __vox_cam(2)); }\n";
    if (!have("vox_dist")) t += "fn vox_dist() -> f32 { return __vox_cam(13); }\n";
    if (!have("vox_ray"))
        t += "fn vox_ray(x: f32, y: f32) -> vec3 {\n"
             "    let z: f32 = 2.0 / __vox_cam(12);\n"
             "    let a: f32 = (x + 0.5 - 80.0) * z;\n"
             "    let b: f32 = (71.5 - y) * z;\n"
             "    return normalize(vec3(__vox_cam(3) + __vox_cam(6) * a + __vox_cam(9) * b, __vox_cam(4) + __vox_cam(7) * a + __vox_cam(10) * b, __vox_cam(5) + __vox_cam(8) * a + __vox_cam(11) * b));\n"
             "}\n";
    bool view_ok = true;
    if (own_view) {
        static const std::set<std::string> want = {"pos", "front", "right", "up", "zoom", "mid_x", "mid_y"};
        std::set<std::string> got;
        for (const FieldDecl& f : view->fields) got.insert(f.name);
        view_ok = got == want;
    }
    if (view_ok && !have("vox_eye"))
        t += "fn vox_eye() -> View {\n"
             "    let p: vec3 = vox_pos();\n"
             "    let f: vec3 = vec3(__vox_cam(3), __vox_cam(4), __vox_cam(5));\n"
             "    let r: vec3 = vec3(__vox_cam(6), __vox_cam(7), __vox_cam(8));\n"
             "    let u: vec3 = vec3(__vox_cam(9), __vox_cam(10), __vox_cam(11));\n"
             "    return View { pos: p, front: f, right: r, up: u, zoom: 2.0 / __vox_cam(12), mid_x: 80.0, mid_y: 72.0 };\n"
             "}\n";
    t += "fn ember_grid_get_vox(x: i64, y: i64, z: i64) -> u8 { return __vox_get(x, y, z) as u8; }\n"
         "fn ember_grid_set_vox(x: i64, y: i64, z: i64, v: u8) { vox_set(x, y, z, v as i64); }\n";   // a write in a shader is refused: vox_set is not available there
    // last, so that no line of the library moves (the generated text of today's shaders is pinned, `#line` numbers included)
    if (!have("vox_top")) t += "fn vox_top(x: i64, z: i64) -> i64 { return __vox_top(x, z); }\n";   // the highest block of a column, -1 for none (plan 10.3)
    if (!have("vox_home")) t += "fn vox_home(i: i64) -> i64 { return __vox_home(i); }\n";   // an endless world: the low 32 bits of the place the shader counts from (home), x for 0, z for 1; 0 in a bounded one
    if (census.calls("vox_run") && !have("vox_run")) t += "fn vox_run(h: Hit) -> i64 { return __vox_run(h.x as i64, h.y as i64, h.z as i64); }\n";   // running liquid: its height in eighths | its way << 4
    return f32_literals(t);
}

}  // namespace

// Returns false (with errs) when the cart cannot be prepared. `active` = the cart has an @shader.
void shader_set_fillers(const std::map<std::string, std::pair<int, bool>>* f) { g_fillers = f; }
bool shader_fillers_set() { return g_fillers != nullptr; }

bool shader_language_prepass(Program& prog, const std::string& src, std::vector<ShaderDiag>& errs) {
    Census census;
    for (const char* n : {"vec2", "vec3", "dot", "dist", "length", "normalize", "cross", "walk"}) census.add_hot(n);
    for (const char* n : kVoxCalls) census.add_hot(n);
    for (const GlobalDecl& g : prog.globals) if (has_struct(g.ty.get())) census.add_hot(g.name);
    if (g_fillers) for (const auto& f : *g_fillers) census.add_hot(f.first);
    for (const FuncDecl& f : prog.funcs) if (struct_in_signature(f)) census.add_hot(f.name);
    std::unordered_map<std::string, bool> calm;   // the functions without anything of a vector (Census)
    for (FuncDecl& f : prog.funcs) {
        census.touches = struct_in_signature(f);
        if (too_deep_block(f.body, 0, census)) {
            errs.push_back({f.loc.line, f.loc.col, "expression or nesting too deep for the console: split it into smaller pieces"});
            return false;
        }
        auto at = calm.emplace(f.name, !census.touches);
        if (!at.second && census.touches) at.first->second = false;
    }
    Prep P{prog, src, errs, {}, {}, {}, {}, false};
    for (const FuncDecl& f : prog.funcs) P.user_names.insert(f.name);
    for (const StructDecl& s : prog.structs) P.user_names.insert(s.name);
    P.vec_on = !P.user_names.count("vec2") && !P.user_names.count("vec3");
    P.vox_on = vox_used(prog, P.user_names, census);
    if (P.vox_on) {
        P.vox_decl.name = "vox";
        P.vox_decl.grid = {1, 1, 1};
        auto u8 = std::make_shared<Type>();
        u8->prim = Prim::U8;
        P.vox_decl.ty = std::make_shared<Type>();
        P.vox_decl.ty->array_len = 1;
        P.vox_decl.ty->elem = u8;
        // walk(vox, from, dir, reach) is the console's own walk
        if (census.calls("walk"))
          for (FuncDecl& f : prog.funcs)
            walk_block(f.body, [](Stmt&) {}, [&](ExprPtr& slot) {
                auto* c = ast_as<CallExpr*>(slot.get());
                if (!c || c->receiver || !c->module_alias.empty() || c->name != "walk" || c->args.size() != 4) return;
                auto* id = ast_as<Ident*>(c->args[0].get());
                if (!id || id->name != "vox") return;
                c->name = "vox_walk";
                c->args.erase(c->args.begin());
            });
    }

    // J6 (plan 10.13): a plain read `cells[i]` of a global u8 array inside shader code reads 0 outside the array on the chip. The processor stopped the pixel there;
    // it now calls the console's own `ember_arr_get_NAME(i)` (0 outside), which the GLSL writer turns back into the very text of today, so the chip's text is unchanged.
    std::set<std::string> arr_used;
    std::map<std::string, Loc> arr_loc;   // where the cart first reads each array: the generated read reports that line, not a line of the generated text
    {
        std::unordered_map<std::string, FuncDecl*> byn;
        for (FuncDecl& f : prog.funcs) byn[f.name] = &f;
        std::set<std::string> reach, arrs;
        std::vector<std::string> work;
        for (const FuncDecl& f : prog.funcs) for (const Annotation& an : f.annotations) if (an.name == "shader") work.push_back(f.name);
        while (!work.empty()) {
            const std::string n = work.back();
            work.pop_back();
            if (!reach.insert(n).second) continue;
            auto it = byn.find(n);
            if (it == byn.end()) continue;
            walk_block(it->second->body, [](Stmt&) {}, [&](ExprPtr& slot) {
                if (auto* c = ast_as<CallExpr*>(slot.get())) if (byn.count(c->name) && !reach.count(c->name)) work.push_back(c->name);
            });
        }
        for (const GlobalDecl& g : prog.globals) {
            const Type* t = g.ty.get();
            if (t && t->array_len > 0 && t->struct_name.empty() && !t->is_slice && t->elem && t->elem->prim == Prim::U8 && t->elem->struct_name.empty() && !t->elem->array_len && !t->elem->is_slice)
                arrs.insert(g.name);
        }
        for (const std::string& n : reach) {
            auto it = byn.find(n);
            if (it == byn.end() || arrs.empty()) continue;
            FuncDecl& f = *it->second;
            std::set<std::string> locals;
            for (const Param& pm : f.params) locals.insert(pm.name);
            walk_block(f.body, [&](Stmt& st) {
                if (auto* l = ast_as<LetStmt*>(&st)) locals.insert(l->name);
                if (auto* fs = ast_as<ForStmt*>(&st)) if (fs->init) locals.insert(fs->init->name);
            }, [](ExprPtr&) {});
            walk_block(f.body, [](Stmt&) {}, [&](ExprPtr& slot) {
                auto* ix = ast_as<IndexExpr*>(slot.get());
                if (!ix || !ix->more.empty()) return;
                auto* id = ast_as<Ident*>(ix->base.get());
                if (!id || locals.count(id->name) || !arrs.count(id->name)) return;
                arr_used.insert(id->name);
                if (!arr_loc.count(id->name)) arr_loc[id->name] = ix->loc;
                std::vector<ExprPtr> a;
                a.push_back(std::move(ix->index));
                slot = call("ember_arr_get_" + id->name, std::move(a), ix->loc);
            });
        }
    }

    // generated text: the vector prelude and one pair of grid functions for each @grid global
    std::string gen;
    if (P.vec_on) gen += kVecPrelude;
    for (const GlobalDecl& g : prog.globals) {
        if (g.grid.empty()) continue;
        const std::string el = elem_name(g.ty.get());
        if (g.ty == nullptr || g.ty->array_len == 0 || el.empty() || el == "bool") {
            errs.push_back({g.loc.line, g.loc.col, "@grid goes on a global array of numbers: `@grid(20, 18) global cave: u8[360];`"});
            continue;
        }
        int64_t cells = 1;
        for (int64_t d : g.grid) cells *= d;
        if (cells > int64_t(g.ty->array_len)) {
            std::string sides;
            for (size_t i = 0; i < g.grid.size(); ++i) sides += (i ? ", " : "") + std::to_string(g.grid[i]);
            errs.push_back({g.loc.line, g.loc.col, "@grid(" + sides + ") needs " + std::to_string(cells) + " cells, but `" + g.name + "` has " + std::to_string(g.ty->array_len)});
            continue;
        }
        const char* ax[3] = {"x", "y", "z"};
        std::string params, test, idx;
        for (size_t i = 0; i < g.grid.size(); ++i) {
            params += std::string(i ? ", " : "") + ax[i] + ": i64";
            test += std::string(i ? " || " : "") + ax[i] + " < 0 || " + ax[i] + " >= " + std::to_string(g.grid[i]);
        }
        // x fastest, then y, then z
        idx = "x";
        if (g.grid.size() >= 2) idx = "y * " + std::to_string(g.grid[0]) + " + x";
        if (g.grid.size() == 3) idx = "(z * " + std::to_string(g.grid[1]) + " + y) * " + std::to_string(g.grid[0]) + " + x";
        gen += "fn ember_grid_get_" + g.name + "(" + params + ") -> " + el + " { if (" + test + ") { return 0 as " + el + "; } return " + g.name + "[" + idx + "]; }\n";
        gen += "fn ember_grid_gets_" + g.name + "(s: " + el + "[], " + params + ") -> " + el + " { if (" + test + ") { return 0 as " + el + "; } return s[" + idx + "]; }\n";
        gen += "fn ember_grid_sets_" + g.name + "(s: " + el + "[], " + params + ", v: " + el + ") { if (" + test + ") { return; } s[" + idx + "] = v; }\n";
        gen += "fn ember_grid_set_" + g.name + "(" + params + ", v: " + el + ") { if (" + test + ") { return; } " + g.name + "[" + idx + "] = v; }\n";
    }
    {   // deep(colour, brightness, distance): lit() with a distance in bits 16..30, 1/128 block, stored +1 (0 means none)
        const bool uses_deep = !P.user_names.count("deep") && census.calls("deep");
        if (uses_deep)
            gen += f32_literals("fn deep(c: i64, b: i64, d: f32) -> i64 {\n"
                                "    let mut q: f32 = 0.0;\n"
                                "    if (d > 0.0) { q = d * 128.0 + 0.5; }\n"
                                "    q = min(q, 32766.0);\n"
                                "    return lit(c, b) | ((q as i64 + 1) << 16);\n"
                                "}\n");
    }
    {   // smoothstep(a, b, x): GLSL's own word, as a helper of plain Ember (the same function runs on the CPU and is written for the chip); only when the cart uses it
        const bool uses = !P.user_names.count("smoothstep") && census.calls("smoothstep");
        if (uses)
            gen += f32_literals("fn smoothstep(a: f32, b: f32, x: f32) -> f32 {\n"
                                "    let t: f32 = min(max((x - a) / (b - a), 0.0), 1.0);\n"
                                "    return t * t * (3.0 - 2.0 * t);\n"
                                "}\n");
    }
    if (P.vox_on) gen += vox_prelude(prog, P.user_names, P.vec_on, errs, prog.funcs.empty() ? Loc{1, 1} : prog.funcs[0].loc, census);
    // (last: the lines the other generated functions report stay what they were)
    for (const GlobalDecl& g : prog.globals)
        if (arr_used.count(g.name))
            gen += "fn ember_arr_get_" + g.name + "(i: i64) -> u8 { if (i < 0 || i >= " + std::to_string(g.ty->array_len) + ") { if (__in_px() != 0) { return 0 as u8; } } return " + g.name + "[i]; }\n";   // (0 outside only while a pixel is worked out: in the game the plain read below stops as before)
    if (!errs.empty()) return false;
    if (!gen.empty()) {
        LexResult lr = tokenize(gen, "<shader-prelude>");
        if (!lr.ok) { errs.push_back({0, 0, "internal: the shader prelude did not lex: " + lr.error}); return false; }
        ParseResult pr = parse(std::move(lr.toks));
        if (!pr.ok) { errs.push_back({0, 0, "internal: the shader prelude did not parse: " + pr.error}); return false; }
        for (StructDecl& s : pr.program.structs) prog.structs.push_back(std::move(s));
        for (FuncDecl& f : pr.program.funcs) {
            if (!calm.empty() && struct_in_signature(f) && census.calls(f.name.c_str()) && !census.hot.count(f.name)) calm.clear();   // (a word of the console the census did not know for one with a struct: the long way for all)
            if (f.name.compare(0, 14, "ember_arr_get_") == 0) {
                auto at = arr_loc.find(f.name.substr(14));
                if (at != arr_loc.end()) {
                    const Loc L = at->second;
                    f.loc = L;
                    walk_block(f.body, [&](Stmt& st) { st.loc = L; }, [&](ExprPtr& e) { e->loc = L; });
                }
            }
            prog.funcs.push_back(std::move(f));
        }
    }
    P.reindex();
    if (!P.specialise()) return false;
    P.reindex();
    // locals first (every `let` of a function is known to the rewrite), then the rewrite itself
    for (FuncDecl& f : prog.funcs) {
        if (f.name.rfind("ember_v", 0) == 0 || f.name.rfind("ember_dot", 0) == 0 || f.name.rfind("ember_len", 0) == 0 || f.name.rfind("ember_norm", 0) == 0 || f.name.rfind("ember_cross", 0) == 0) continue;   // the prelude is written in plain scalars
        if (auto at = calm.find(f.name); at != calm.end() && at->second) continue;   // nothing of a vector in it: nothing to rewrite
        P.locals.clear();
        for (const Param& p : f.params) P.locals[p.name] = Prep::tag(p.ty.get());
        P.note_lets(f.body);
        P.rewrite_function(f);
        P.hoist_block(f.body);
    }
    return errs.empty();
}

// ---- 32-bit whole numbers in shader code (before sema) ----
// A graphics chip has 32-bit ints, the CPU path has 64. So that a hash, an index or a product gives the same picture on both, the CPU
// code of a function a shader reaches wraps every i64 `+ - * <<` and negation to 32 bits (as `(e as i32) as i64`, which the GLSL writer
// passes through unchanged), masks shift counts with 31 (as the GLSL does), and clamps a float before it becomes a whole number.
namespace {
std::shared_ptr<Type> int_type(Prim p) { auto t = std::make_shared<Type>(); t->prim = p; return t; }
ExprPtr wrap32(ExprPtr e) {
    const Loc l = e->loc;
    auto inner = std::make_unique<CastExpr>();
    inner->loc = l; inner->operand = std::move(e); inner->to = int_type(Prim::I32);
    auto outer = std::make_unique<CastExpr>();
    outer->loc = l; outer->operand = std::move(inner); outer->to = int_type(Prim::I64);
    return outer;
}
ExprPtr wrap_u32(ExprPtr e) {
    const Loc l = e->loc;
    auto inner = std::make_unique<CastExpr>();
    inner->loc = l; inner->operand = std::move(e); inner->to = int_type(Prim::U32);
    auto outer = std::make_unique<CastExpr>();
    outer->loc = l; outer->operand = std::move(inner); outer->to = int_type(Prim::U64);
    return outer;
}
ExprPtr int_lit(int64_t v, Loc l) { auto n = std::make_unique<IntLit>(); n->v = v; n->loc = l; return n; }
ExprPtr typed_int_lit(int64_t v, Prim p, Loc l) {
    ExprPtr n = int_lit(v, l);
    if (p == Prim::I64) return n;
    auto c = std::make_unique<CastExpr>();
    c->loc = l; c->operand = std::move(n); c->to = int_type(p);
    return c;
}
ExprPtr float_lit(double v, Loc l) { auto n = std::make_unique<FloatLit>(); n->v = v; n->is_f32 = true; n->loc = l; return n; }
ExprPtr mask31(ExprPtr e, Prim p = Prim::I64) {
    const Loc l = e->loc;
    if (ast_as<IntLit*>(e.get())) return e;   // a constant count is checked by the shader writer
    auto b = std::make_unique<BinExpr>();
    b->op = BinExpr::Op::And; b->loc = l; b->lhs = std::move(e); b->rhs = typed_int_lit(31, p, l);
    return b;
}
bool zero_divisor_possible(const Expr& d) {
    if (auto* i = ast_as<const IntLit*>(&d)) return i->v == 0;
    return true;
}
bool is_int_type(const Type* t) {
    if (!t) return false;
    switch (t->prim) { case Prim::I8: case Prim::I16: case Prim::I32: case Prim::I64: case Prim::U8: case Prim::U16: case Prim::U32: case Prim::U64: return true; default: return false; }
}
bool is_exact_int_prim(Prim p) {
    switch (p) { case Prim::I8: case Prim::I16: case Prim::I32: case Prim::I64: case Prim::U8: case Prim::U16: case Prim::U32: case Prim::U64: return true; default: return false; }
}
std::optional<Prim> exact_prim_of_type(const Type* t) {
    if (!t || t->is_slice || t->array_len > 0 || !t->struct_name.empty()) return std::nullopt;
    if (is_exact_int_prim(t->prim)) return t->prim;
    return std::nullopt;
}
}  // namespace

void shader_wrap32(Program& prog, const std::unordered_set<std::string>& reach) {
    std::vector<ShaderDiag> sink;
    Prep Q{prog, std::string(), sink, {}, {}, {}, {}, false};
    for (const FuncDecl& f : prog.funcs) Q.user_names.insert(f.name);
    Q.reindex();
    std::map<std::string, std::optional<Prim>> local_prims;
    std::function<std::optional<Prim>(const Expr&)> infer_prim = [&](const Expr& e) -> std::optional<Prim> {
        shaderkit::shader_stack();
        if (ast_as<const IntLit*>(&e)) return Prim::I64;
        if (auto* x = ast_as<const Ident*>(&e)) {
            auto l = local_prims.find(x->name);
            if (l != local_prims.end()) return l->second;
            auto g = Q.globals.find(x->name);
            if (g != Q.globals.end()) return exact_prim_of_type(g->second->ty.get());
            return std::nullopt;
        }
        if (auto* x = ast_as<const FieldExpr*>(&e)) {
            const std::string st = Q.infer(*x->base);
            auto it = Q.structs.find(st);
            if (it != Q.structs.end())
                for (const FieldDecl& fd : it->second->fields)
                    if (fd.name == x->field) return exact_prim_of_type(fd.ty.get());
            return std::nullopt;
        }
        if (auto* x = ast_as<const CallExpr*>(&e)) {
            auto f = Q.funcs.find(x->name);
            if (f != Q.funcs.end() && f->second->ret) return exact_prim_of_type(f->second->ret.get());
            return std::nullopt;
        }
        if (auto* x = ast_as<const CastExpr*>(&e)) return exact_prim_of_type(x->to.get());
        if (auto* x = ast_as<const UnaryExpr*>(&e)) return infer_prim(*x->operand);
        if (auto* x = ast_as<const TernaryExpr*>(&e)) return infer_prim(*x->then_e);
        if (auto* x = ast_as<const AssignExpr*>(&e)) return infer_prim(*x->target);
        if (auto* x = ast_as<const BinExpr*>(&e)) {
            switch (x->op) {
            case BinExpr::Op::Eq: case BinExpr::Op::Neq: case BinExpr::Op::Lt: case BinExpr::Op::Le:
            case BinExpr::Op::Gt: case BinExpr::Op::Ge: case BinExpr::Op::LAnd: case BinExpr::Op::LOr:
                return std::nullopt;
            default: break;
            }
            const auto lp = infer_prim(*x->lhs), rp = infer_prim(*x->rhs);
            if (lp && rp && (*lp == Prim::U64 || *rp == Prim::U64)) {
                if (ast_as<const IntLit*>(x->rhs.get()) || ast_as<const IntLit*>(x->lhs.get()) || *lp == *rp) return Prim::U64;
            }
            return lp ? lp : rp;
        }
        if (auto* x = ast_as<const IndexExpr*>(&e)) {
            if (auto* id = ast_as<const Ident*>(x->base.get())) {
                auto g = Q.globals.find(id->name);
                if (g != Q.globals.end() && g->second->ty && g->second->ty->elem) return exact_prim_of_type(g->second->ty->elem.get());
            }
        }
        return std::nullopt;
    };
    std::function<void(Block&)> note_prims = [&](Block& b) {
        for (StmtPtr& sp : b.stmts) {
            if (!sp) continue;
            if (auto* l = ast_as<LetStmt*>(sp.get())) {
                local_prims[l->name] = l->ty && !l->ty->is_void() ? exact_prim_of_type(l->ty.get())
                                                                  : (l->init ? infer_prim(*l->init) : std::nullopt);
            }
            if (auto* fs = ast_as<ForStmt*>(sp.get()))
                if (fs->init) local_prims[fs->init->name] = fs->init->ty && !fs->init->ty->is_void() ? exact_prim_of_type(fs->init->ty.get()) : std::optional<Prim>(Prim::I64);
            each_stmt(*sp, [](ExprPtr&) {}, [&](Block& nb) { note_prims(nb); });
        }
    };
    std::function<void(ExprPtr&)> slot = [&](ExprPtr& p) {
        each_child(*p, [&](ExprPtr& c) { slot(c); });
        if (auto* id = ast_as<Ident*>(p.get())) {   // a global whole number reaches the chip as an int: one past 32 bits is cut to the nearest (gpu_view), and the processor reads it the same way
            if (!Q.locals.count(id->name) && Q.globals.count(id->name) && Q.infer(*p) == "i64") {
                const Loc l = p->loc;
                std::vector<ExprPtr> a;
                a.push_back(std::move(p));
                p = call("__g32", std::move(a), l);   // (the writer leaves it out: the chip's text is the same)
            }
            return;
        }
        if (auto* b = ast_as<BinExpr*>(p.get())) {
            if ((b->op == BinExpr::Op::Div || b->op == BinExpr::Op::Mod) && zero_divisor_possible(*b->rhs) && (Q.infer(*b) == "i64" || Q.infer_wide(*b) == "i64")) {
                // a whole number divided by 0 is 0 on the chip (e_idiv, e_imod); the processor's `/` stopped the pixel. The guarded call gives 0, and the writer
                // gives the chip the operator's own text. A divisor that is a written number other than 0 cannot be 0 and stays as it is.
                const Loc l = b->loc;
                std::vector<ExprPtr> a;
                a.push_back(std::move(b->lhs));
                a.push_back(std::move(b->rhs));
                p = call(b->op == BinExpr::Op::Div ? "__zdiv" : "__zmod", std::move(a), l);
                return;
            }
            const bool shift = b->op == BinExpr::Op::Shl || b->op == BinExpr::Op::Shr;
            const bool arith = b->op == BinExpr::Op::Add || b->op == BinExpr::Op::Sub || b->op == BinExpr::Op::Mul || b->op == BinExpr::Op::Shl;
            if ((arith || shift) && Q.infer(*b) == "i64") {
                if (shift) b->rhs = mask31(std::move(b->rhs));
                if (arith) p = wrap32(std::move(p));
            } else if ((arith || shift) && infer_prim(*b) == Prim::U64) {
                // GLSL compiles u64 to 32-bit uint, while the CPU runs 64-bit: wrap u64 ops to 32 bits and mask shifts with 31 (as u32)
                if (shift) {
                    const auto rp = infer_prim(*b->rhs);
                    b->rhs = mask31(std::move(b->rhs), rp ? *rp : Prim::U64);
                }
                if (arith) p = wrap_u32(std::move(p));
            } else if (shift && infer_prim(*b) == Prim::U32) {
                // GLSL masks u32 shift counts with 31u; the CPU masks with 63
                const auto rp = infer_prim(*b->rhs);
                b->rhs = mask31(std::move(b->rhs), rp ? *rp : Prim::U32);
            } else if (arith && Q.infer_wide(*b) == "i64") {
                // a whole number made from one of the console's own words (`frame() * 1000000000`, `hash(a, b) * 70001`): the chip wraps it at 32 bits by
                // itself, the processor has to be told (it was not, and the two pictures parted). The cast writes nothing for the chip.
                p = wrap32(std::move(p));
            }
            return;
        }
        if (auto* u = ast_as<UnaryExpr*>(p.get())) {
            if (u->op == UnaryExpr::Op::Neg) {
                if (Q.infer(*u->operand) == "i64" || Q.infer_wide(*u->operand) == "i64") p = wrap32(std::move(p));
                else if (infer_prim(*u->operand) == Prim::U64) p = wrap_u32(std::move(p));
            }
            return;
        }
        if (auto* c = ast_as<CastExpr*>(p.get())) {
            if (is_int_type(c->to.get()) && Q.infer(*c->operand) == "f32") {
                const Loc l = c->loc;
                std::vector<ExprPtr> args;
                args.push_back(std::move(c->operand));
                args.push_back(float_lit(-2147483648.0, l));
                args.push_back(float_lit(2147483520.0, l));
                {   // J7: the chip's cast of a NaN is the lowest whole number (measured on Mesa and on the handheld's Mali): the processor's `__sat` says the same; the writer leaves it out
                    std::vector<ExprPtr> sa;
                    sa.push_back(call("__clamp", std::move(args), l));
                    c->operand = call("__sat", std::move(sa), l);
                }
            } else if (is_int_type(c->to.get()) && Q.infer_wide(*c->operand) == "f32") {
                // a float from one of the console's own words (`floor(x * 1.0e9) as i64`, `(exp(x) * 2.0) as i64`): the chip's cast clamps it (e_f2i),
                // the processor's did not. `__sat` is the same clamp for the processor alone: the writer leaves it out, so the chip's text stays.
                const Loc l = c->loc;
                std::vector<ExprPtr> args;
                args.push_back(std::move(c->operand));
                c->operand = call("__sat", std::move(args), l);
            }
            return;
        }
        if (auto* a = ast_as<AssignExpr*>(p.get())) {
            if (auto* tc = ast_as<CallExpr*>(a->target.get()))   // the target of an assignment is a place, not a read: undo the global's 32-bit cut there (the check that refuses it comes later)
                if (tc->name == "__g32" && tc->args.size() == 1) a->target = std::move(tc->args[0]);
            if (!a->compound) return;
            const auto op = *a->compound;
            const bool is_i64_t = Q.infer(*a->target) == "i64";
            const auto tp = is_i64_t ? std::optional<Prim>(Prim::I64) : infer_prim(*a->target);
            if (!tp) return;
            if (*tp == Prim::I64) {
                if ((op == BinExpr::Op::Div || op == BinExpr::Op::Mod) && zero_divisor_possible(*a->value)) {
                    if (ExprPtr t = clone_simple(*a->target)) {
                        const Loc l = a->loc;
                        std::vector<ExprPtr> args;
                        args.push_back(std::move(t));
                        args.push_back(std::move(a->value));
                        a->value = call(op == BinExpr::Op::Div ? "__zdiv" : "__zmod", std::move(args), l);
                        a->compound = std::nullopt;
                    }
                    return;
                }
                if (op == BinExpr::Op::Shl || op == BinExpr::Op::Shr) a->value = mask31(std::move(a->value));
                if (op == BinExpr::Op::Add || op == BinExpr::Op::Sub || op == BinExpr::Op::Mul || op == BinExpr::Op::Shl) {
                    ExprPtr t = clone_simple(*a->target);
                    if (!t) return;
                    auto bin = std::make_unique<BinExpr>();
                    bin->op = op; bin->loc = a->loc; bin->lhs = std::move(t); bin->rhs = std::move(a->value);
                    a->value = wrap32(std::move(bin));
                    a->compound = std::nullopt;
                }
                return;
            }
            if (*tp == Prim::U64) {
                if (op == BinExpr::Op::Shl || op == BinExpr::Op::Shr) {
                    const auto rp = infer_prim(*a->value);
                    a->value = mask31(std::move(a->value), rp ? *rp : Prim::U64);
                }
                if (op == BinExpr::Op::Add || op == BinExpr::Op::Sub || op == BinExpr::Op::Mul || op == BinExpr::Op::Shl) {
                    ExprPtr t = clone_simple(*a->target);
                    if (!t) return;
                    auto bin = std::make_unique<BinExpr>();
                    bin->op = op; bin->loc = a->loc; bin->lhs = std::move(t); bin->rhs = std::move(a->value);
                    a->value = wrap_u32(std::move(bin));
                    a->compound = std::nullopt;
                }
                return;
            }
            if (*tp == Prim::U32 && (op == BinExpr::Op::Shl || op == BinExpr::Op::Shr)) {
                const auto rp = infer_prim(*a->value);
                a->value = mask31(std::move(a->value), rp ? *rp : Prim::U32);
            }
        }
    };
    std::function<void(Block&)> block = [&](Block& b) {
        for (StmtPtr& sp : b.stmts) {
            if (!sp) continue;
            if (auto* fs = ast_as<ForStmt*>(sp.get())) { block(fs->body); continue; }   // a loop's own counter stays as written
            each_stmt(*sp, [&](ExprPtr& p) { slot(p); }, [&](Block& nb) { block(nb); });
        }
    };
    for (FuncDecl& f : prog.funcs) {
        if (!reach.count(f.name)) continue;
        Q.locals.clear();
        local_prims.clear();
        for (const Param& p : f.params) {
            Q.locals[p.name] = Prep::tag(p.ty.get());
            local_prims[p.name] = exact_prim_of_type(p.ty.get());
        }
        Q.note_lets(f.body);
        note_prims(f.body);
        block(f.body);
    }
}

}  // namespace ember::console
