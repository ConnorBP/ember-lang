// console_shader.cpp - see console_shader.hpp. Four parts: the compile-time pre-pass, the hidden natives, the frame list of
// `shade` calls with the CPU version that resolves them, and the ec_shade_* ABI hosts that draw shaders themselves use.
#include <set>
#include "load_timing.hpp"
#include "console_shader.hpp"
#include "shader_text.hpp"
#include "console_noise.hpp"
#include "console_shader_scan.hpp"

#include "binding_builder.hpp"
#include "console_internal.hpp"
#include "console_vox.hpp"
#include "console_vox_far.hpp"
#include "console_vox_internal.hpp"
#include "console_vox_gpu.hpp"
#include "console_vox_sun.hpp"
#include "ember_console.hpp"
#include "lexer.hpp"
#include "parser.hpp"
#include "shader_ast.hpp"

#include <algorithm>
#include <cstdlib>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include "ast_cast.hpp"

namespace ember::console {

// =========================================================================================== compile time
namespace {

ExprPtr make_int(int64_t v, Loc l) {
    auto e = std::make_unique<IntLit>();
    e->v = v;
    e->loc = l;
    return e;
}

bool g_force_turns = false, g_retry_turns = false;

// `noise(x, y)`, `noise(x, y, z)`, `perlin(..)`, `hash(a, b)`, `hash(a, b, c)` and `layers(n, noise(..))` (plan 10.4): the hidden native is picked by the number of arguments.
// True when the call was one of these (renamed, or refused with a message).
bool noise_call(CallExpr& c, std::vector<ShaderDiag>& errs) {
    const std::string& n = c.name;
    const size_t k = c.args.size();
    auto bad = [&](const std::string& m) { errs.push_back({c.loc.line, c.loc.col, m}); return true; };
    if (n == "noise" || n == "perlin") {
        if (k != 2 && k != 3) return bad("`" + n + "` takes a place: `" + n + "(x, y)` or `" + n + "(x, y, z)`");
        c.name = "__" + n + std::to_string(k);
        return true;
    }
    if (n == "hash") {
        if (k != 2 && k != 3) return bad("`hash` takes two or three whole numbers: `hash(x as i64, y as i64)`");
        c.name = "__hash" + std::to_string(k);
        return true;
    }
    if (n == "hills3") {   // hills3(seed, size, x, y, z) -> __hills3(seed * 32 + size, x, y, z)
        if (k != 5) return bad("`hills3` takes a seed, a size and a place: `hills3(seed, size, x, y, z)`");
        auto mul = std::make_unique<BinExpr>();
        mul->loc = c.loc; mul->op = BinExpr::Op::Mul; mul->lhs = std::move(c.args[0]); mul->rhs = make_int(32, c.loc);
        auto add = std::make_unique<BinExpr>();
        add->loc = c.loc; add->op = BinExpr::Op::Add; add->lhs = std::move(mul); add->rhs = std::move(c.args[1]);
        c.args.erase(c.args.begin());
        c.args[0] = std::move(add);
        c.name = "__hills3";
        return true;
    }
    if (n == "layers") {
        auto* nn = k == 2 ? ast_as<IntLit*>(c.args[0].get()) : nullptr;
        auto* in = k == 2 ? ast_as<CallExpr*>(c.args[1].get()) : nullptr;
        const bool inner_ok = in && (in->name == "noise" || in->name == "perlin") && (in->args.size() == 2 || in->args.size() == 3);
        if (!nn || nn->v < 1 || nn->v > 6 || !inner_ok)
            return bad("`layers` takes a number from 1 to 6 and `noise(...)` or `perlin(...)`: `layers(4, noise(x * 0.05, y * 0.05))`");
        const size_t dims = in->args.size();
        const int64_t count = nn->v;
        const Loc nloc = nn->loc;
        const std::string name = "__layers" + std::to_string(dims) + (in->name == "noise" ? "n" : "p") + (dims == 3 ? std::to_string(count) : std::string());
        std::vector<ExprPtr> inner = std::move(in->args);
        c.name = name;
        c.args.clear();   // the number and the inner call go; the inner arguments stay
        if (dims == 2) {   // 2D takes the number as an f32, 3D has it in the name. Kept for the GLSL text (its function takes a float, GLSL ES 3.00 has no int to float conversion) and its pins: the JIT never needed it, and the interpreter takes these shapes since the typed list and the general call cover them (interp_native_shape_typed)
            auto fl = std::make_unique<FloatLit>();
            fl->loc = nloc; fl->v = double(count); fl->is_f32 = true;
            c.args.push_back(std::move(fl));
        }
        for (ExprPtr& a : inner) c.args.push_back(std::move(a));
        return true;
    }
    return false;
}

// `if (__turn(k) != 0) { break; }` at the top of every loop that has a `break` or a `return` (the loops inside first are numbered later: pre-order)
void insert_turns(Block& b, int& next) {
    for (StmtPtr& sp : b.stmts) {
        Stmt* s = sp.get();
        if (auto* f = ast_as<ForStmt*>(s)) {
            const bool exits = shaderkit::loop_has_exit(*f);
            const int id = exits ? next++ : -1;
            insert_turns(f->body, next);
            if (exits) {
                const Loc l = f->loc;
                auto call = std::make_unique<CallExpr>();
                call->loc = l;
                call->name = "__turn";
                call->args.push_back(make_int(id, l));
                auto cmp = std::make_unique<BinExpr>();
                cmp->loc = l;
                cmp->op = BinExpr::Op::Neq;
                cmp->lhs = std::move(call);
                cmp->rhs = make_int(0, l);
                auto iff = std::make_unique<IfStmt>();
                iff->loc = l;
                iff->cond = std::move(cmp);
                auto br = std::make_unique<BreakStmt>();
                br->loc = l;
                iff->then_b.stmts.push_back(std::move(br));
                f->body.stmts.insert(f->body.stmts.begin(), std::move(iff));
            }
        } else if (auto* i = ast_as<IfStmt*>(s)) {
            insert_turns(i->then_b, next);
            if (i->has_else) insert_turns(i->else_b, next);
        } else if (auto* bs = ast_as<BlockStmt*>(s)) {
            insert_turns(bs->block, next);
        } else if (auto* w = ast_as<WhileStmt*>(s)) {
            insert_turns(w->body, next);
        } else if (auto* sw = ast_as<SwitchStmt*>(s)) {   // a loop in a case counts its turns like any other
            for (SwitchCase& c : sw->cases) insert_turns(c.body, next);
        }
    }
}

}  // namespace

void shader_force_turns(bool on) { g_force_turns = on; }
bool shader_take_retry() { const bool r = g_retry_turns; g_retry_turns = false; return r; }

std::string shader_plain_message(const std::string& msg) {
    auto numeric = [](const std::string& t) {
        static const char* const k[] = {"i8", "i16", "i32", "i64", "u8", "u16", "u32", "u64", "f32", "f64", "int", "float"};
        for (const char* n : k) if (t == n) return true;
        return false;
    };
    // "let type mismatch (i64 = u8)", "return type mismatch (got f32, fn returns i64)", "operator requires same-type operands (got f32 and i64)"
    auto between = [&](const std::string& open, const std::string& sep, const std::string& close, std::string& a, std::string& b) {
        const size_t o = msg.find(open);
        if (o == std::string::npos) return false;
        const size_t s = msg.find(sep, o + open.size()), c = msg.find(close, s == std::string::npos ? o : s);
        if (s == std::string::npos || c == std::string::npos) return false;
        a = msg.substr(o + open.size(), s - o - open.size());
        b = msg.substr(s + sep.size(), c - s - sep.size());
        return true;
    };
    std::string a, b;
    // The language says what to write for most of these by now ("...; write `x as i64`"): then nothing is added, except for a whole array.
    const bool advised = msg.find("; write `") != std::string::npos || msg.find("; an integer literal") != std::string::npos;
    if (msg.rfind("let type mismatch (", 0) == 0 && between("(", " = ", ")", a, b)) {
        if (!advised && numeric(a) && numeric(b))
            return msg + ": the value is a " + b + " and the name is a " + a + ". Write `as " + a + "` after the value" +
                   (b == "u8" ? " (a cell of an array is a u8)" : "");
        if (b.size() > 2 && b.back() == ']' && a.find('[') == std::string::npos)
            return msg + ": that is a whole array. A shader reads one cell at a time: `name[i]`, or `name[x, y]` for a grid";
        return msg;
    }
    if (!advised && msg.rfind("return type mismatch (got ", 0) == 0 && between("(got ", ", fn returns ", ")", a, b) && numeric(a) && numeric(b))
        return msg + ": write `as " + b + "` after the value";
    if (!advised && msg.rfind("operator requires same-type operands (got ", 0) == 0 && between("(got ", " and ", ")", a, b) && numeric(a) && numeric(b))
        return msg + ": a number of one kind does not mix with another. Write `as " + a + "` after the " + b + ", or `as " + b + "` after the " + a;
    if (!advised && msg.rfind("comparison requires same-type operands (got ", 0) == 0 && between("(got ", " and ", ")", a, b) && numeric(a) && numeric(b))
        return msg + ": write `as " + a + "` after the " + b + ", or `as " + b + "` after the " + a;
    // The language may add a guess of its own ("; did you mean 'pget'?"); here the shader's advice is the better one.
    auto unknown = [&](const char* name) { const std::string m = std::string("unknown function '") + name + "'"; return msg == m || msg.rfind(m + ";", 0) == 0; };
    if (unknown("before") || unknown("before_light"))
        return msg.substr(0, msg.find(';')) + ": only a shader can read the picture of the tick before (the game cannot). Write it inside an `@shader` function, or read the screen with `pget` while you draw";
    if (unknown("walk"))
        return msg.substr(0, msg.find(';')) + ": `walk` takes four things, `walk(vox, from, direction, reach)`. To see what a pixel hits, write `let h: Hit = vox_see(x, y, reach);`";
    return msg;
}

constexpr int kMaxGridSide = 1024;                       // plan 10.5: two sides up to 1,024
constexpr int kMaxGrids = 4;                             // grids in a cart (a texture unit each on a chip)
constexpr int64_t kMaxGridBytes = int64_t(4) << 20;      // 4 MB of cells together

// The names that begin with `__` are the console's own: what the pre-pass writes into a program (`__shade`, `__turn`) and the natives behind the library's functions. They take numbers
// that the console made, so the text of a cart may not call one, however the call is written (a method, from a namespace, a name in brackets). Asked before the pre-pass adds anything.
// The language looks after its own `__ember_*` itself; `__fstring_to_string` is what the parser writes for a text with a value in it.
bool inner_calls(Program& prog, std::vector<ShaderDiag>& errs) {
    const size_t before = errs.size();
    const auto inner = [](const std::string& n) { return n.size() > 2 && n[0] == '_' && n[1] == '_' && n.compare(0, 8, "__ember_") != 0 && n != "__fstring_to_string"; };
    const auto look = [&](Expr& e) {
        if (errs.size() != before) return;   // (one is enough)
        auto* c = ast_as<CallExpr*>(&e);
        if (!c) return;
        const Ident* id = c->indirect_target ? ast_as<Ident*>(c->indirect_target.get()) : nullptr;
        const std::string* n = inner(c->name) ? &c->name : id && inner(id->name) ? &id->name : nullptr;
        if (n) errs.push_back({c->loc.line, c->loc.col, "`" + *n + "` begins with `__`: such names are the console's own, and a cart cannot call them"});
    };
    for (FuncDecl& f : prog.funcs) shaderkit::visit_block(f.body, look);   // (the body of a function literal is a function of the program, too)
    for (GlobalDecl& g : prog.globals) if (g.init) shaderkit::visit_expr(*g.init, look);
    for (EnumDecl& d : prog.enums) for (EnumVariant& v : d.variants) if (v.explicit_value) shaderkit::visit_expr(*v.explicit_value, look);
    for (StaticAssertStmt& a : prog.static_asserts) if (a.cond) shaderkit::visit_expr(*a.cond, look);
    return errs.size() != before;
}

bool shader_prepare(Program& prog, ShadePrep& prep, std::vector<ShaderDiag>& errs, const std::string& src) {
    prep = ShadePrep{};
    if (inner_calls(prog, errs)) return true;
    std::unordered_set<std::string> user;
    for (const FuncDecl& f : prog.funcs) user.insert(f.name);
    for (const FuncDecl& f : prog.funcs) {   // `@grid(w, h)` is for the shader that fills a grid: on a plain function it would do nothing, so it is said
        bool has_grid = false, has_shader = false;
        for (const Annotation& a : f.annotations) { has_grid = has_grid || a.name == "grid"; has_shader = has_shader || a.name == "shader"; }
        if (has_grid && !has_shader)
            errs.push_back({f.loc.line, f.loc.col, "`@grid(w, h)` goes with `@shader` on a function that fills a grid: write `@grid(w, h) @shader fn " + f.name + "(x: i64, y: i64) -> i64 { ... }` (to read a global array as a grid, `@grid` goes on the `global` line)"});
    }
    std::map<std::string, std::pair<int, bool>> fillers;   // plan 10.12: the shaders marked `@grid(w, h)` fill a grid instead of drawing
    for (const FuncDecl& f : prog.funcs)
        for (const Annotation& a : f.annotations)
            if (a.name == "shader") {
                if (prep.names.size() >= size_t(kMaxCartShaders)) {   // before any work on them
                    errs.push_back({f.loc.line, f.loc.col, "a cart may have " + std::to_string(kMaxCartShaders) + " shaders, and `" + f.name + "` is one more: let one shader draw several things, chosen by a global"});
                    return true;
                }
                prep.names.push_back(f.name);
                prep.grid_of.push_back(-1);
                for (const Annotation& ga : f.annotations)
                    if (ga.name == "grid") {
                        auto num = [](const std::string& t, int* v) {
                            if (t.empty() || t.size() > 5) return false;
                            int n = 0;
                            for (char ch : t) { if (ch < '0' || ch > '9') return false; n = n * 10 + (ch - '0'); }
                            *v = n;
                            return true;
                        };
                        int gw = 0, gh = 0;
                        if (prep.grid_of.back() >= 0) {   // a second `@grid` on the same function: it would make a grid that no shader fills
                            errs.push_back({f.loc.line, f.loc.col, "`" + f.name + "` has two `@grid` lines: a shader fills one grid, so write `@grid(w, h)` once"});
                            continue;
                        }
                        if (ga.args.size() != 2 || !num(ga.args[0], &gw) || !num(ga.args[1], &gh) || gw < 1 || gh < 1 || gw > kMaxGridSide || gh > kMaxGridSide) {
                            errs.push_back({f.loc.line, f.loc.col, "`@grid(w, h)` on a shader takes the grid's width and height, each from 1 to " + std::to_string(kMaxGridSide) + ": `@grid(80, 72) @shader`"});
                            continue;
                        }
                        const bool fl = f.ret && f.ret->prim == Prim::F32 && f.ret->struct_name.empty();
                        int64_t bytes = int64_t(gw) * gh * 4;
                        for (const ShadePrep::Grid& og : prep.grids) bytes += int64_t(og.w) * og.h * 4;
                        if (prep.grids.size() >= size_t(kMaxGrids) || bytes > kMaxGridBytes) {
                            errs.push_back({f.loc.line, f.loc.col, "a cart may have " + std::to_string(kMaxGrids) + " grids and 4 MB of them together (4 bytes a cell): `" + f.name + "` is over that"});
                            continue;
                        }
                        prep.grids.push_back({f.name, gw, gh, fl, int(prep.names.size()) - 1});
                        prep.grid_of.back() = int(prep.grids.size()) - 1;
                        fillers[f.name] = {int(prep.grids.size()) - 1, fl};
                    }
                int pw = 1, ph = 1;
                if (!a.args.empty()) {   // `@shader(2, 2)`: coarser pixels by the author's choice (plan 10.1)
                    auto num = [](const std::string& t, int* v) {
                        if (t.empty() || t.size() > 2) return false;
                        int n = 0;
                        for (char ch : t) { if (ch < '0' || ch > '9') return false; n = n * 10 + (ch - '0'); }
                        *v = n;
                        return true;
                    };
                    if (a.args.size() != 2 || !num(a.args[0], &pw) || !num(a.args[1], &ph) || pw < 1 || pw > 4 || ph < 1 || ph > 4) {
                        errs.push_back({f.loc.line, f.loc.col, "`@shader(w, h)` takes the width and the height of one drawn pixel, each from 1 to 4 screen pixels: `@shader(2, 2)`"});
                        pw = ph = 1;
                    }
                }
                if (prep.grid_of.back() >= 0) pw = ph = 1;
                prep.pix.push_back({pw, ph});
            }
    if (prep.names.empty()) {
        // `shade(name)` in a cart with no shader at all: say what is missing (the language would only say "unknown function 'shade'")
        if (!user.count("shade"))
            for (FuncDecl& f : prog.funcs)
                shaderkit::visit_block(f.body, [&](Expr& e) {
                    auto* c = ast_as<CallExpr*>(&e);
                    if (!c || c->name != "shade" || !c->module_alias.empty() || c->receiver || !errs.empty()) return;
                    auto* id = c->args.empty() ? nullptr : ast_as<Ident*>(c->args.back().get());
                    errs.push_back({c->loc.line, c->loc.col, std::string("`shade` needs the name of a function marked `@shader`, and this cart has none") +
                                                                 (id && user.count(id->name) ? ": write `@shader` in the line above `fn " + id->name + "`" : "")});
                });
        return !errs.empty();
    }
    prep.active = true;
    prep.turns = g_force_turns;
    struct FillersScope {   // the prepass reads `fillers` through a pointer: it must not outlive this call, whatever the prepass throws
        explicit FillersScope(const std::map<std::string, std::pair<int, bool>>* f) { shader_set_fillers(f); }
        ~FillersScope() { shader_set_fillers(nullptr); }
    };
    LtMark lt;
    bool prepass_ok;
    {
        FillersScope scope(fillers.empty() ? nullptr : &fillers);
        prepass_ok = shader_language_prepass(prog, src, errs);
    }
    if (!prepass_ok) return true;
    lt.to(LtPhase::ShPrepass);

    // the functions a shader can reach are shader code: `pget` and the maths there are the shader's
    std::unordered_map<std::string, FuncDecl*> by_name;
    for (FuncDecl& f : prog.funcs) by_name[f.name] = &f;
    std::unordered_set<std::string> reach;
    std::vector<std::string> work = prep.names;
    while (!work.empty()) {
        const std::string n = work.back();
        work.pop_back();
        if (!reach.insert(n).second) continue;
        auto it = by_name.find(n);
        if (it == by_name.end()) continue;
        shaderkit::visit_block(it->second->body, [&](Expr& e) {
            if (auto* c = ast_as<CallExpr*>(&e))
                if (by_name.count(c->name) && !reach.count(c->name)) work.push_back(c->name);
        });
    }

    lt.to(LtPhase::ShReach);
    shader_wrap32(prog, reach);
    lt.to(LtPhase::ShWrap);

    struct Ren { const char* to; bool shader_only; };
    static const std::unordered_map<std::string, Ren> ren = {
        {"lit", {"__lit", false}},     {"dither", {"__dither", false}}, {"frame", {"__frame", false}},
        {"fract", {"__fract", false}}, {"mix", {"lerp_f32", false}},    {"min", {"__min", false}},
        {"max", {"__max", false}},     {"clamp", {"__clamp", false}},   {"abs", {"__abs", false}},
        {"sin", {"__sin", true}},      {"cos", {"__cos", true}},        {"tan", {"__tan", true}},
        {"atan2", {"__atan2", true}},  {"exp", {"__exp", true}},        {"log", {"__log", true}},
        {"pow", {"__pow", true}},      {"pget", {"__spget", true}},
        {"before", {"__before", true}}, {"before_light", {"__before_light", true}},
        {"hills", {"__hills", false}}, {"bits", {"__bits", false}}, {"low_bit", {"__low_bit", false}},
    };
    std::unordered_map<std::string, int> shader_index;
    for (size_t i = 0; i < prep.names.size(); ++i) shader_index[prep.names[i]] = int(i);
    std::unordered_set<std::string> global_names;
    for (const GlobalDecl& g : prog.globals) global_names.insert(g.name);

    for (FuncDecl& f : prog.funcs) {
        const bool in_shader_code = reach.count(f.name) != 0;
        shaderkit::visit_block(f.body, [&](Expr& e) {
            // a shader works in f32: a bare number there is an f32, so `-1.0`, `2.0 * 3.0` and `c ? 1.0 : 0.0` just work
            if (in_shader_code)
                if (auto* fl = ast_as<FloatLit*>(&e)) fl->is_f32 = true;
            auto* c = ast_as<CallExpr*>(&e);
            if (!c || !c->module_alias.empty() || c->receiver) return;
            if (c->name == "shade" && !user.count("shade")) {
                if (c->args.size() != 1 && c->args.size() != 5) {
                    errs.push_back({c->loc.line, c->loc.col, "`shade` takes a shader, or x, y, w, h and a shader: shade(name) or shade(0, 96, 160, 48, name)"});
                    return;
                }
                auto* id = ast_as<Ident*>(c->args.back().get());
                if (!id) {
                    errs.push_back({c->loc.line, c->loc.col, "`shade` needs the name of a function marked `@shader`"});
                    return;
                }
                auto si = shader_index.find(id->name);
                if (si == shader_index.end()) {
                    const std::string what = user.count(id->name) ? "a function, but it is not marked `@shader`"
                                                                  : (global_names.count(id->name) ? "a number" : "not a function marked `@shader`");
                    errs.push_back({c->loc.line, c->loc.col, "`shade` needs the name of a function marked `@shader`; `" + id->name + "` is " + what});
                    return;
                }
                if (prep.grid_of[size_t(si->second)] >= 0) {
                    errs.push_back({c->loc.line, c->loc.col, "`" + id->name + "` fills a grid (`@grid`), it does not draw: call `fill(" + id->name + ")`, and read it in a shader that draws, `" + id->name + "[x, y]`"});
                    return;
                }
                const Loc l = c->loc;
                auto rect = std::make_unique<CallExpr>();
                rect->loc = l;
                rect->name = "__shade_rect";
                if (c->args.size() == 1) {
                    rect->args.push_back(make_int(0, l));
                    rect->args.push_back(make_int(0, l));
                    rect->args.push_back(make_int(kScreenW, l));
                    rect->args.push_back(make_int(kScreenH, l));
                } else {
                    for (size_t i = 0; i < 4; ++i) rect->args.push_back(std::move(c->args[i]));
                }
                c->args.clear();
                c->name = "__shade";
                c->args.push_back(std::move(rect));
                c->args.push_back(make_int(si->second, l));
                return;
            }
            if ((c->name == "__gget_i" || c->name == "__gget_f") && !in_shader_code) {
                errs.push_back({c->loc.line, c->loc.col, "only a shader can read a grid (the game cannot): read it inside a shader, and let the shader draw what you want to show"});
                return;
            }
            if (c->name == "fill" && !user.count("fill")) {
                if (in_shader_code) {
                    errs.push_back({c->loc.line, c->loc.col, "a shader cannot fill a grid: call `fill(name)` in your tick, before `shade`"});
                    return;
                }
                auto* id = c->args.size() == 1 ? ast_as<Ident*>(c->args[0].get()) : nullptr;
                const auto fi = id ? shader_index.find(id->name) : shader_index.end();
                if (!id || fi == shader_index.end() || prep.grid_of[size_t(fi->second)] < 0) {
                    errs.push_back({c->loc.line, c->loc.col, "`fill` takes the name of a grid: a function marked `@grid(w, h) @shader`, as in `fill(water)`"});
                    return;
                }
                const Loc l = c->loc;
                c->name = "__fill";
                c->args.clear();
                c->args.push_back(make_int(fi->second, l));
                return;
            }
            if (!user.count(c->name) && noise_call(*c, errs)) return;
            auto it = ren.find(c->name);
            if (it == ren.end() || user.count(c->name)) return;
            if (it->second.shader_only && !in_shader_code) return;
            c->name = it->second.to;
        });
    }

    lt.to(LtPhase::ShRename);
    // a shader takes the pixel and returns a colour
    for (size_t i = 0; i < prep.names.size(); ++i) {
        const FuncDecl* f = by_name[prep.names[i]];
        if (prep.grid_of[i] >= 0) {   // a grid's shader takes the cell and returns its value: a whole number or an f32
            const bool gok = f->params.size() == 2 && f->params[0].ty && f->params[1].ty && f->params[0].ty->prim == Prim::I64 && f->params[1].ty->prim == Prim::I64 &&
                             f->params[0].ty->struct_name.empty() && f->params[1].ty->struct_name.empty() && f->ret && f->ret->struct_name.empty() &&
                             (f->ret->prim == Prim::I64 || f->ret->prim == Prim::F32);
            if (!gok) errs.push_back({f->loc.line, f->loc.col, "a shader that fills a grid takes the cell as `(x: i64, y: i64)` and returns one number, `i64` or `f32`"});
            continue;
        }
        const bool ok = f->params.size() == 2 && f->params[0].ty && f->params[1].ty && f->params[0].ty->prim == Prim::F32 &&
                        f->params[1].ty->prim == Prim::F32 && f->params[0].ty->struct_name.empty() && f->params[1].ty->struct_name.empty() &&
                        f->ret && f->ret->prim == Prim::I64 && f->ret->struct_name.empty();
        if (!ok) errs.push_back({f->loc.line, f->loc.col, "a shader takes the pixel as `(x: f32, y: f32)` and returns `i64`"});
    }
    if (!errs.empty()) return true;

    // the turn counter (plan 10.1): the first statement of every loop with an exit in shader code takes the turn off the budget
    if (prep.turns)
        for (FuncDecl& f : prog.funcs)
            if (reach.count(f.name)) insert_turns(f.body, prep.turn_count);

    // the CPU drivers, appended as parsed declarations (never as prepended text: line numbers stay the cart's)
    std::string drv;
    for (size_t i = 0; i < prep.names.size(); ++i)
        if (prep.grid_of[i] >= 0)   // a cell: the whole number, or the f32's bits (the same 32 bits a chip stores)
            drv += "fn ember_shader_driver_" + std::to_string(i) + "() -> i64 { return " + (prep.grids[size_t(prep.grid_of[i])].is_float ? "__fbits(" : "(") + prep.names[i] + "(__px_x() as i64, __px_y() as i64)); }\n";
        else
            drv += "fn ember_shader_driver_" + std::to_string(i) + "() -> i64 { return " + prep.names[i] + "(__px_x(), __px_y()); }\n";
    LexResult lr = tokenize(drv, "<shader-drivers>");
    if (!lr.ok) {
        errs.push_back({0, 0, "internal: shader driver text did not lex: " + lr.error});
        return true;
    }
    ParseResult pr = parse(std::move(lr.toks));
    if (!pr.ok) {
        errs.push_back({0, 0, "internal: shader driver text did not parse"});
        return true;
    }
    for (FuncDecl& f : pr.program.funcs) prog.funcs.push_back(std::move(f));
    lt.to(LtPhase::ShTail);
    return true;
}

bool shader_build(const Program& prog, const std::unordered_map<std::string, int>& slots, const GlobalsBlock& gb, const StructLayoutTable& layouts,
                  const ShadePrep& prep, ShaderSet& out, std::vector<ShaderDiag>& errs, std::vector<ShaderDiag>& warns) {
    out.list.clear();
    out.turn_cost.assign(size_t(std::max(prep.turn_count, 0)), 0);   // (one place for each counter the pre-pass put in)
    int64_t text = 0;   // of all programs together
    const auto too_long = [&](const ShaderEntry& e) {
        text += int64_t(e.g.glsl.size());
        if (text <= kCartShaderTextLimit) return false;
        errs.push_back({e.loc.line, e.loc.col, "with `" + e.name + "` the shaders of this cart are " + shaderkit::commas(text) + " bytes of program together; the limit is " + shaderkit::commas(kCartShaderTextLimit) + ". Use fewer shaders, or shorter helpers"});
        return true;
    };
    for (size_t i = 0; i < prep.names.size(); ++i) {
        ShaderEntry e;
        e.name = prep.names[i];
        const auto si = slots.find(e.name);
        const auto di = slots.find("ember_shader_driver_" + std::to_string(i));
        if (si == slots.end() || di == slots.end()) {
            errs.push_back({0, 0, "internal: shader '" + e.name + "' has no slot"});
            continue;
        }
        e.fn_slot = si->second;
        e.drv_slot = di->second;
        const FuncDecl* fd = nullptr;
        for (const FuncDecl& f : prog.funcs)
            if (f.slot == e.fn_slot) fd = &f;
        if (!fd) continue;
        e.loc = fd->loc;
        if (i < prep.pix.size()) { e.pw = prep.pix[i].first; e.ph = prep.pix[i].second; }
        e.g.pw = e.pw;
        e.g.ph = e.ph;
        if (i < prep.grid_of.size() && prep.grid_of[i] >= 0) {
            const ShadePrep::Grid& gd = prep.grids[size_t(prep.grid_of[i])];
            e.grid = prep.grid_of[i];
            e.gw = gd.w; e.gh = gd.h; e.gfloat = gd.is_float;
            e.g.grid_w = gd.w; e.g.grid_h = gd.h; e.g.grid_float = gd.is_float;
        }
        e.g.turns_pass = prep.turns;
        e.g.turn_count = prep.turn_count;
        if (!shader_to_glsl(prog, *fd, gb, layouts, e.g)) {
            if (e.g.needs_turns && !prep.turns) { g_retry_turns = true; errs.push_back({0, 0, "(prepared again with the turn counter)"}); return false; }
            for (const ShaderDiag& d : e.g.errs) errs.push_back(d);
            if (e.g.errs.empty()) errs.push_back({fd->loc.line, fd->loc.col, "this shader is not inside what a shader can do"});
            continue;
        }
        if (too_long(e)) return false;
        for (const ShaderDiag& d : e.g.warns) warns.push_back(d);
        if (e.grid >= 0 && (e.g.reads_pict || e.g.reads_last || e.g.uses_vox)) {   // (a negative result is a cell like any other)
            errs.push_back({fd->loc.line, fd->loc.col, "a shader that fills a grid works on cells, not on the picture: it cannot use `pget`, `before` or the block world"});
            continue;
        }
        if (e.g.reads_pict || (e.grid < 0 && e.g.can_leave)) {   // J5: a shader that reads the picture or returns -1, in a cart that never clears it: each tick's picture is built on the one before and only 8 can be kept
            bool clears = false;
            for (const FuncDecl& f : prog.funcs)
                shaderkit::visit_block(const_cast<Block&>(f.body), [&](Expr& x) {
                    if (auto* c = ast_as<CallExpr*>(&x)) if (c->name == "cls" && c->module_alias.empty() && !c->receiver) clears = true;
                });
            if (!clears) {
                if (e.g.reads_pict)
                    warns.push_back({fd->loc.line, fd->loc.col, "`" + e.name + "` reads the picture with `pget`, and nothing in this cart calls `cls`: each tick's picture is built on the one before, only " + std::to_string(kMaxShadeCalls) + " of them can be kept, "
                                     "and after " + std::to_string(kMaxShadeCalls) + " ticks the picture stands still. Call `cls(c)` before `shade` every tick. (To read the picture of the tick before, a glow that lingers, use `before(x, y)` and `before_light(x, y)`.)"});
                else
                    warns.push_back({fd->loc.line, fd->loc.col, "`" + e.name + "` returns a negative number (such as `-1`) to leave a pixel, and nothing in this cart calls `cls`: each tick's picture is built on the one before, only " + std::to_string(kMaxShadeCalls) + " of them can be kept, "
                                     "and after " + std::to_string(kMaxShadeCalls) + " ticks the picture stands still. Call `cls(c)` before `shade` every tick."});
            }
        }
        uint64_t h = 1469598103934665603ull;
        for (unsigned char ch : e.g.glsl) { h ^= ch; h *= 1099511628211ull; }
        e.hash = h;
        // (ret_dyn: the processor keeps the game's pixel for any negative number, as the chip does)
        // EMBER_SHADER_KEEP_PICTURE=1 (tests and benches): every call keeps the picture under it, as if its shader could leave a pixel, whatever it returns
        static const bool keep_all = std::getenv("EMBER_SHADER_KEEP_PICTURE") != nullptr;
        e.needs_pic = e.g.reads_pict || e.g.can_leave || e.g.ret_dyn || keep_all;
        for (const auto& tc : e.g.turn_cost) {
            if (tc.first >= 0 && size_t(tc.first) < out.turn_cost.size()) out.turn_cost[size_t(tc.first)] = tc.second;
        }
        out.list.push_back(std::move(e));
    }
    // A cart that makes an endless world (a call of vox_endless anywhere) gets a second text of each shader that reads `vox`, with the places of the window counted from home
    // (the prelude of endless_vox_glsl). A shade call takes the one for the world the cart has when it calls `shade`. The first texts stay as they are, byte for byte.
    bool endless_cart = false;
    for (const FuncDecl& f : prog.funcs)
        shaderkit::visit_block(const_cast<Block&>(f.body), [&](Expr& x) {
            if (auto* c = ast_as<CallExpr*>(&x)) if (c->name == "vox_endless" && c->module_alias.empty() && !c->receiver) endless_cart = true;
        });
    bool far_cart = false;   // an @far function: the endless text's vox_see may return a hit on the far map
    for (const FuncDecl& f : prog.funcs) for (const Annotation& a : f.annotations) if (a.name == "far") far_cart = true;
    if (endless_cart && errs.empty()) {
        const size_t n = out.list.size();
        for (size_t i = 0; i < n; ++i) {
            if (!out.list[i].g.uses_vox || out.list[i].grid >= 0) continue;
            const FuncDecl* fd = nullptr;
            for (const FuncDecl& f : prog.funcs)
                if (f.slot == out.list[i].fn_slot) fd = &f;
            if (!fd) continue;
            ShaderEntry t = out.list[i];
            t.g = GlslOut();
            t.g.pw = t.pw; t.g.ph = t.ph; t.g.turns_pass = prep.turns; t.g.turn_count = prep.turn_count;
            t.g.endless = true;
            t.g.far = far_cart;
            t.for_endless = true;
            t.twin = -1;
            if (!shader_to_glsl(prog, *fd, gb, layouts, t.g)) {
                if (t.g.needs_turns && !prep.turns) { g_retry_turns = true; errs.push_back({0, 0, "(prepared again with the turn counter)"}); return false; }   // as for the main build above
                for (const ShaderDiag& d : t.g.errs) errs.push_back(d);
                if (t.g.errs.empty()) errs.push_back({fd->loc.line, fd->loc.col, "this shader is not inside what a shader can do in an endless world"});
                continue;
            }
            if (too_long(t)) return false;
            uint64_t h = 1469598103934665603ull;
            for (unsigned char ch : t.g.glsl) { h ^= ch; h *= 1099511628211ull; }
            t.hash = h;
            out.list[i].twin = int(out.list.size());
            out.list.push_back(std::move(t));
        }
    }
    return errs.empty();
}

// =========================================================================================== deterministic maths (5.3)
// Only + - * / and bit casts: the same bits on x64, ARM64 and both web modules (the core is built without contraction).
namespace {

constexpr float kPi = 3.14159265358979f, kHalfPi = 1.57079632679490f, kTwoPi = 6.28318530717959f;

float f_floor(float x) {
    if (!(x > -8388608.0f && x < 8388608.0f)) return x;
    const float t = float(int32_t(x));
    return t > x ? t - 1.0f : t;
}
float f_sin(float x) {
    if (!(x > -500000.0f && x < 500000.0f)) return 0.0f;   // k * 6.28125 stays exact up to here (k below 83,000)
    float k = f_floor(x * (1.0f / kTwoPi) + 0.5f);
    float r = x - k * 6.28125f - k * 0.0019353071795864769f;   // 2 pi in two parts
    if (r > kHalfPi) r = kPi - r;
    else if (r < -kHalfPi) r = -kPi - r;
    const float r2 = r * r;
    return r * (1.0f + r2 * (-1.6666667e-1f + r2 * (8.3333337e-3f + r2 * (-1.9841270e-4f + r2 * 2.7557319e-6f))));
}
float f_cos(float x) { return f_sin(x + kHalfPi); }
float f_tan(float x) { return f_sin(x) / f_cos(x); }
float f_atan_unit(float z) {   // |z| <= 1
    const float z2 = z * z;
    return z * (0.99997726f + z2 * (-0.33262347f + z2 * (0.19354346f + z2 * (-0.11643287f + z2 * (0.05265332f + z2 * -0.01172120f)))));
}
float f_atan2(float y, float x) {
    if (x == 0.0f && y == 0.0f) return 0.0f;
    const float ax = x < 0 ? -x : x, ay = y < 0 ? -y : y;
    float a = ay > ax ? kHalfPi - f_atan_unit(ax / ay) : f_atan_unit(ay / ax);
    if (x < 0) a = kPi - a;
    return y < 0 ? -a : a;
}
float f_exp(float x) {
    if (!(x > -87.0f)) return 0.0f;
    if (x > 88.0f) x = 88.0f;
    const float t = x * 1.44269504f;
    const float k = f_floor(t);
    const float f = (t - k) * 0.693147181f;   // e^f for f in [0, ln 2)
    const float p = 1.0f + f * (1.0f + f * (0.5f + f * (1.6666667e-1f + f * (4.1666668e-2f + f * (8.3333337e-3f + f * 1.3888889e-3f)))));
    const int32_t bits = (int32_t(k) + 127) << 23;
    float s;
    std::memcpy(&s, &bits, 4);
    return p * s;
}
float f_log(float x) {
    if (!(x > 0.0f)) return -87.3365f;
    int32_t b;
    std::memcpy(&b, &x, 4);
    const int32_t e = ((b >> 23) & 255) - 127;
    b = (b & 0x7fffff) | 0x3f800000;
    float m;
    std::memcpy(&m, &b, 4);
    if (m > 1.41421356f) { m *= 0.5f; }
    const int32_t ee = e + (m < 1.0f ? 1 : 0);
    const float s = (m - 1.0f) / (m + 1.0f), s2 = s * s;
    const float l = 2.0f * s * (1.0f + s2 * (0.33333334f + s2 * (0.2f + s2 * (0.14285715f + s2 * 0.11111111f))));
    return l + float(ee) * 0.693147181f;
}
float f_pow(float b, float e) {
    if (e == 0.0f) return 1.0f;
    if (b == 0.0f) return 0.0f;
    if (b < 0.0f) {
        const float ie = f_floor(e);
        if (ie != e) return 0.0f;
        const float r = f_exp(e * f_log(-b));
        return (ie > -16777216.0f && ie < 16777216.0f && (int32_t(ie) & 1)) ? -r : r;   // from 2^24 on every float is even, and past 2^31 a cast is the processor's choice
    }
    return f_exp(e * f_log(b));
}

// ---- the natives. Plain functions over int64 / f32 like ext_math's: no throw, no allocation ----
extern "C" {
float n_sin(float x) { return f_sin(x); }
float n_cos(float x) { return f_cos(x); }
float n_tan(float x) { return f_tan(x); }
float n_atan2(float y, float x) { return f_atan2(y, x); }
float n_exp(float x) { return f_exp(x); }
float n_log(float x) { return f_log(x); }
float n_pow(float b, float e) { return f_pow(b, e); }
float n_fract(float x) { return x - f_floor(x); }
}

int64_t dither_value(int64_t x, int64_t y) {
    const int xi = int(x & 7), yi = int(y & 7), xx = xi ^ yi;
    int v = 0;
    for (int i = 2; i >= 0; --i) v = v * 4 + (((yi >> i) & 1) << 1) + ((xx >> i) & 1);
    return v;
}

// ---- state of the CPU version: what the running pixel sees ----
float g_px_x = 0, g_px_y = 0;
int64_t g_frame = -1;   // the tick of the shade call being worked out; -1 outside one (the game's own `frame()` is then the device's)
const uint8_t* g_pic = nullptr;      // the picture as it was at `shade`: palette index per pixel, or null
int g_pic_cam_x = 0, g_pic_cam_y = 0;
struct LastPic { uint8_t idx[kFbBytes]; uint8_t lvl[kFbBytes]; };   // a picture as shown: colour and light (255 = no light of its own)
const LastPic* g_last_cur = nullptr;   // the picture before, for the call being drawn (before / before_light)

extern "C" {
float n_px_x() { return g_px_x; }
float n_px_y() { return g_px_y; }
float n_dither(float x, float y) {
    const float fx = !(x > -1e9f) ? -1e9f : (x > 1e9f ? 1e9f : x), fy = !(y > -1e9f) ? -1e9f : (y > 1e9f ? 1e9f : y);   // (a NaN too: its cast is another number on every processor)
    return (float(dither_value(int64_t(fx), int64_t(fy))) + 0.5f) / 64.0f;
}
// whole-number noise and hashes (plan 10.4): console_noise.hpp, the twin of the GLSL prelude
int64_t n_hash2(int64_t a, int64_t b) { return int64_t(nz::hh(int32_t(uint32_t(uint64_t(a))), int32_t(uint32_t(uint64_t(b)))) >> 16); }
int64_t n_hash3(int64_t a, int64_t b, int64_t c) { return int64_t(nz::hh3(int32_t(uint32_t(uint64_t(a))), int32_t(uint32_t(uint64_t(b))), int32_t(uint32_t(uint64_t(c)))) >> 16); }
float n_noise2(float x, float y) { return nz::noise2(x, y); }
float n_noise3(float x, float y, float z) { return nz::noise3(x, y, z); }
float n_perlin2(float x, float y) { return nz::perlin2(x, y); }
float n_perlin3(float x, float y, float z) { return nz::perlin3(x, y, z); }
float n_layers2n(float n, float x, float y) { return nz::layers(int32_t(n < 1.0f ? 1.0f : (n > 6.0f ? 6.0f : n)), 0, x, y, 0.0f); }
}   // extern "C"
template <int N, int W> float n_layers3(float x, float y, float z) { return nz::layers(N, W, x, y, z); }   // n is part of the name (kept for the GLSL names and pins; four floats are no problem for either back end)
extern "C" {
float n_layers2p(float n, float x, float y) { return nz::layers(int32_t(n < 1.0f ? 1.0f : (n > 6.0f ? 6.0f : n)), 2, x, y, 0.0f); }
int64_t n_hills(int64_t seed, int64_t size, int64_t x, int64_t z) { return nz::hills(uint32_t(uint64_t(seed)), int32_t(std::min<int64_t>(std::max<int64_t>(size, 0), 16)), int32_t(uint32_t(uint64_t(x))), int32_t(uint32_t(uint64_t(z)))); }
// hills3 gets its seed and size as one number, seed * 32 + size (kept for the GLSL function, which takes it so; five whole numbers are no problem for either back end): only the seed's low 27 bits count
int64_t n_hills3(int64_t sd, int64_t x, int64_t y, int64_t z) {
    const int32_t w = int32_t(uint32_t(uint64_t(sd)));
    return nz::hills3(uint32_t(w >> 5), std::min(std::max(w & 31, 0), 16), int32_t(uint32_t(uint64_t(x))), int32_t(uint32_t(uint64_t(y))), int32_t(uint32_t(uint64_t(z))));
}
// how many bits of the low 32 are set, and the lowest set one (-1: none): GLSL ES 3.00 has neither, the prelude writes them out (plan 10.6)
int64_t n_bits(int64_t a) { return __builtin_popcount(uint32_t(uint64_t(a))); }
int64_t n_low_bit(int64_t a) { const uint32_t v = uint32_t(uint64_t(a)); return v == 0 ? -1 : __builtin_ctz(v); }
// the clamp of the chip's float to int cast (e_f2i); a NaN is the lowest whole number, as measured on Mesa and Mali (J7, plan 10.13); for a float the pre-pass could not type before (shader_wrap32)
float n_sat(float x) { return x != x ? -2147483648.0f : x < -2147483648.0f ? -2147483648.0f : (x > 2147483520.0f ? 2147483520.0f : x); }
// `/` and `%` of whole numbers in shader code when the divisor may be 0 (shader_wrap32): 0, as the chip's e_idiv and e_imod give; the lowest 32-bit number by -1 stays itself
int64_t n_zdiv(int64_t a, int64_t b) { return b == 0 ? 0 : (b == -1 ? (a == -2147483648LL ? a : -a) : a / b); }
int64_t n_zmod(int64_t a, int64_t b) { return (b == 0 || b == -1) ? 0 : a % b; }
int64_t n_g32(int64_t v) { return v > 2147483647 ? 2147483647 : (v < -2147483648LL ? -2147483648LL : v); }   // a global whole number as the chip gets it (gpu_view)
int64_t n_lit(int64_t c, int64_t b) { return (c & 15) | ((std::min<int64_t>(std::max<int64_t>(b, 0), 100) + 1) << 8); }
// `frame()` is this one name in every function of a cart with a shader: in a pixel it is the tick of its `shade` call (what the chip gets as u_view.z),
// in the game it is the device's count as in any cart.
int64_t n_frame() { return g_frame >= 0 ? g_frame : device().frame_no; }
// ---- the block world in a shader (console_vox_gpu.cpp; the GLSL twin is in shader_glsl.cpp) ----
// The interpreter calls only some shapes of native (all ints, all floats up to 3, a few mixed): so a walk is staged. dir, from and uv store
// their numbers and return 0.0, walk(reach) runs, h(i) reads the hit, paint(id, side) and sky(cell) use the stored uv.
float g_vcam_live[vox::kCamValues];
const float* g_vcam = nullptr;       // the camera of the call being worked out on the CPU, else the live one
float g_vdir[3] = {0, 0, 1}, g_vfrom[3] = {0, 0, 0}, g_vuv[2] = {0, 0};
vox::WalkHit g_vhit;                  // the last walk's hit
float g_vl[3] = {0, 0, 0};            // the last vox_light
float g_vfar = 0.0f;
const float* vcam_now() {
    if (g_vcam) return g_vcam;
    vox::camera(g_vcam_live);
    return &g_vcam_live[0];
}
int64_t n_vox_get(int64_t x, int64_t y, int64_t z) { return vox::cell_id(x, y, z); }
// the y of the highest block of column (x, z), -1 for none or outside the world: one read of the map of heights (plan 10.3)
int64_t n_vox_top(int64_t x, int64_t z) { return vox::column_top(x, z); }
int64_t n_vox_run(int64_t x, int64_t y, int64_t z) { return vox::run_bits(x, y, z); }
// the low 32 bits of home's x (0) or z (anything else): an endless world's places are counted from home, a hit's place is its cell + home (wrapping), 0 in a bounded world
int64_t n_vox_home(int64_t i) { return vox::home_low(int(i)); }
int64_t n_vox_dim(int64_t i) {
    const vox::State& S = vox::state();
    return i == 0 ? S.sx : (i == 1 ? S.sy : (i == 2 ? S.sz : vox::world_top()));
}
float n_vox_cam(int64_t i) { return (i >= 0 && i < vox::kCamValues) ? vcam_now()[i] : 0.0f; }
float n_vox_dir(float x, float y, float z) { g_vdir[0] = x; g_vdir[1] = y; g_vdir[2] = z; return 0.0f; }
float n_vox_from(float x, float y, float z) { g_vfrom[0] = x; g_vfrom[1] = y; g_vfrom[2] = z; return 0.0f; }
float n_vox_uv(float u, float v) { g_vuv[0] = u; g_vuv[1] = v; return 0.0f; }
float n_vox_far(float f) { g_vfar = f; return 0.0f; }
float n_vox_dirc(int64_t i) { return (i >= 0 && i < 3) ? g_vdir[i] : 0.0f; }
const float* g_vaim = nullptr;       // the aim table of the call being worked out on the CPU
float g_vt0 = 0.0f;                  // where the next walk may start
bool g_aim_on = false;               // the aim costs the processor time; off until a measurement says a scene gains (ec_vox_aim)
int g_vgroups = 48;                  // vox_see's walk (it says __vox_start first) may cross more groups than a walk in a shader
float n_vox_start(float x, float y) { g_vgroups = vox::kSeeGroups; g_vt0 = g_vaim ? vox::aim_start(vcam_now(), g_vaim, x, y) : 0.0f; return g_vt0; }
int64_t n_vox_walk(float reach) {
    vox::walk(g_vfrom[0], g_vfrom[1], g_vfrom[2], g_vdir[0], g_vdir[1], g_vdir[2], reach, &g_vhit, std::max(g_vt0, 0.0f), g_vgroups, g_vgroups == vox::kSeeGroups);   // vox_see alone knows the shapes made of boxes; a shader's own walk takes them as whole blocks
    g_vt0 = 0.0f; g_vgroups = 48;
    return g_vhit.id;
}
// vox_see of a world with a far map: the near blocks and then the far map (console_vox_gpu.cpp see_far), the seam sprinkled by the pixel's dither
int64_t n_vox_seefar(float x, float y, float reach) {
    vox::see_far(g_vfrom[0], g_vfrom[1], g_vfrom[2], g_vdir[0], g_vdir[1], g_vdir[2], reach, n_dither(x, y), &g_vhit);
    g_vt0 = 0.0f;
    return g_vhit.id;
}
// the last walk's hit: 0 x, 1 y, 2 z, 3 side, 4 block id, 5 the block's flags & 255, 6 land (1: a cell of the far map), 7 farx (its sun byte and lamp bit)
int64_t n_vox_hi(int64_t i) {
    const vox::WalkHit& h = g_vhit;
    if (i == 8) return h.pane;   // glass and ice: the pane word (console_vox_gpu.hpp WalkHit)
    return i == 0 ? h.x : (i == 1 ? h.y : (i == 2 ? h.z : (i == 3 ? h.side : (i == 4 ? h.id : (i == 6 ? h.land : (i == 7 ? h.farx : h.kind | h.inner << 8))))));   // (5: bit 8 a face inside its cell, for vox_see)
}
float n_vox_h(int64_t i) { return i == 3 ? g_vhit.far : (i == 5 ? g_vhit.u : (i == 6 ? g_vhit.v : (i >= 7 && i <= 9 ? g_vhit.at[i - 7] : (i >= 10 && i <= 12 ? g_vhit.dir[i - 10] : 0.0f)))); }   // (7..9 where a hit behind a pane is, 10..12 the direction the ray has there)
float g_cfrom[3] = {0, 0, 0}, g_cdir[3] = {0, 1, 0};   // what vox_clear stages: apart from g_vfrom and g_vdir, which belong to the last walk's hit
float n_vox_cfrom(float x, float y, float z) { g_cfrom[0] = x; g_cfrom[1] = y; g_cfrom[2] = z; return 0.0f; }
float n_vox_cdir(float x, float y, float z) { g_cdir[0] = x; g_cdir[1] = y; g_cdir[2] = z; return 0.0f; }
float n_vox_clear(float reach) { return vox::clear(g_cfrom[0], g_cfrom[1], g_cfrom[2], g_cdir[0], g_cdir[1], g_cdir[2], reach); }
int64_t n_vox_l3(int64_t cs, int64_t soft1, int64_t soft2) {
    vox::light3(int(cs), int(soft1), int(soft2), g_vuv[0], g_vuv[1], g_vl);
    return 0;
}
float n_vox_l(int64_t i) { return (i >= 0 && i < 3) ? g_vl[i] : 0.0f; }
int64_t n_vox_kind(int64_t id) { return vox::block_flags(int(id & 127)); }
int64_t n_vox_paint(int64_t id, int64_t side) {
    return vox::paint(int(id & 127), int(side), g_vuv[0], g_vuv[1], vox::near_face(g_vfar, g_vdir[0], g_vdir[1], g_vdir[2], int(side)));
}
// four whole numbers: the interpreters (ThinIR, the web module's) call natives of at most four ints; `pk` is the block id, the side << 8 and y << 16, calm in thousandths
int64_t n_vox_skin(int64_t pk, int64_t x, int64_t z, int64_t calm_milli) {
    return vox::skin(int(pk & 127), int((pk >> 8) & 7), int(x), int((pk >> 16) & 0xFFFF), int(z), g_vuv[0], g_vuv[1], g_vfar, g_vdir, n_vox_cam(12), float(calm_milli) * 0.001f, int(n_frame()));
}
float g_sun_n[3] = {0.0f, 1.0f, 0.0f};   // the face's normal, set by __vox_sunn before the point comes (a native takes three numbers at most)
float n_vox_sunn(float nx, float ny, float nz) { g_sun_n[0] = nx; g_sun_n[1] = ny; g_sun_n[2] = nz; return 0.0f; }
float n_vox_sunlit(float x, float y, float z) { const float p[3] = {x, y, z}; return vox::sunlit(p, g_sun_n); }
int64_t n_vox_main(int64_t id, int64_t side) { return vox::paint_main(int(id & 127), int(side)); }
float vox_light_cs(int64_t cs, int which) {
    return vox::light((cs & 511) - 1, ((cs >> 9) & 511) - 1, ((cs >> 18) & 511) - 1, int((cs >> 27) & 7), g_vuv[0], g_vuv[1], which);
}
float n_vox_sky(int64_t cs) { return vox_light_cs(cs, 0); }
float n_vox_lamp(int64_t cs) { return vox_light_cs(cs, 1); }
// before / before_light (plan 10.11): the picture shown at the end of the tick before, as the call being drawn has it (its own `last`; null = nothing was shown:
// colour 0 at light 0). The same coordinates as pget.
int64_t n_before(int64_t x, int64_t y) {
    x -= g_pic_cam_x;
    y -= g_pic_cam_y;
    if (!g_last_cur || uint64_t(x) >= uint64_t(kScreenW) || uint64_t(y) >= uint64_t(kScreenH)) return 0;
    return g_last_cur->idx[y * kScreenW + x];
}
int64_t n_before_light(int64_t x, int64_t y) {
    x -= g_pic_cam_x;
    y -= g_pic_cam_y;
    if (!g_last_cur || uint64_t(x) >= uint64_t(kScreenW) || uint64_t(y) >= uint64_t(kScreenH)) return 0;
    const int l = g_last_cur->lvl[y * kScreenW + x];
    return l > 100 ? 100 : l;
}
// Grids a shader fills (plan 10.12). A grid is w x h cells of 32 bits (a whole number, or an f32's bits). `cur` is what the grid holds (what every shader reads, and
// what a shader reads of its OWN grid while that grid is being filled); a fill writes `nxt` and swaps at its end. The chip's twin is a pair of textures.
struct GridBuf {
    int w = 0, h = 0;
    std::vector<uint32_t> cur, nxt;
};
std::vector<GridBuf> g_grids;
int32_t grid_cell(int64_t k, int64_t x, int64_t y, uint32_t* bits) {
    *bits = 0;
    if (k < 0 || size_t(k) >= g_grids.size()) return 0;
    const GridBuf& g = g_grids[size_t(k)];
    if (uint64_t(x) >= uint64_t(g.w) || uint64_t(y) >= uint64_t(g.h) || g.cur.empty()) return 0;
    *bits = g.cur[size_t(y) * size_t(g.w) + size_t(x)];
    return int32_t(*bits);
}
int64_t n_gget_i(int64_t k, int64_t x, int64_t y) { uint32_t b; return int64_t(grid_cell(k, x, y, &b)); }
float n_gget_f(int64_t k, int64_t x, int64_t y) { uint32_t b; grid_cell(k, x, y, &b); float f; std::memcpy(&f, &b, 4); return f; }
int64_t n_fbits(float f) { uint32_t b; std::memcpy(&b, &f, 4); return int64_t(b); }
int64_t n_spget(int64_t x, int64_t y) {
    if (!g_pic) return 0;
    x -= g_pic_cam_x;
    y -= g_pic_cam_y;
    if (uint64_t(x) >= uint64_t(kScreenW) || uint64_t(y) >= uint64_t(kScreenH)) return 0;
    return g_pic[y * kScreenW + x];
}
}

}  // namespace

// =========================================================================================== the frame list
namespace {

struct ShadeCall {
    int shader = 0;
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;      // clipped, in screen pixels
    int pw = 1, ph = 1;                      // the size of a drawn pixel: the shader's own `@shader(w, h)`, or 2 x 2 when the picture is too heavy (plan 10.1)
    int cam_x = 0, cam_y = 0;
    int64_t frame = 0;
    int dl = 255;
    uint8_t pal[16] = {};
    bool plane = false;
    std::vector<uint8_t> raw;                // the exact bytes of every uniform
    std::vector<uint32_t> u32;               // the same as one 32-bit value each (what a GPU gets)
    std::vector<uint8_t> snap_fb, snap_lp;   // the picture at the call, for a shader that reads it
    std::shared_ptr<const LastPic> last;     // before(): the picture shown at the end of the tick before this call was made (null: an empty screen); shared by the calls of one tick
    int serial = 0;                          // the call's own number, never used twice in a run: a host that keeps what a call drew asks for it by this
    bool has_vcam = false;                   // the shader reads `vox`: the camera at the call (console_vox_gpu.hpp camera())
    float vcam[vox::kCamValues] = {};
    bool endless = false;                    // the world was a window at the call: the places are counted from home, vend says how (console_vox_gpu.hpp end_frame)
    int vend[vox::kEndInts] = {}, vend0[vox::kEndInts] = {};   // what the chip is given, and what the world was at the call (vend is cut to what the chip's copy holds)
    int64_t eye_x = 0, eye_z = 0;            // the eye at the call, 1/256 block (the chip's copy of the world may be behind: the ready count is cut at the plan)
    float aim[vox::kAimW * vox::kAimH] = {};
    vox::SunView sun;                        // the sun map as it was at the call (vox_sunlit): the 9 floats and the buffer; the buffer is not written again before the call is drawn
};

const ShaderSet* g_set = nullptr;
std::vector<int> g_turn_cost;   // loop id -> steps a turn takes off the budget (the set's table)
// The work one picture may cost the processor when it has to draw the shaders itself (no graphics chip, or one that cannot): the units of all pixels
// of all calls together. The bundled games need 15 million at most, the block world example 280 million, and the test shader built to be the worst a pixel
// may be (120 turns of 310 steps over the whole screen) 1,300 million. Past the limit the rest of the picture stays colour 0 and says
// THIS CART NEEDS A GRAPHICS CHIP, and the module's later pictures are not worked out at all (the label stays).
constexpr int64_t kShaderPictureUnits = 1500000000;
int64_t g_picture_units_left = 0;
int64_t g_fill_units_used = 0;                  // what the fills of this tick spent of the picture's units: the picture that follows has the rest (one budget)
constexpr int64_t kFillCellUnits = 256;          // the call of a cell is not in the function's own units: a fixed charge for each cell (about 240 ns of the processor), so a cheap function over a big grid still reaches the limit
constexpr int kStopLinesPerModule = 16;
int g_stop_lines_logged = 0;   // lines about stopped pixels this module has put into the log
bool g_picture_limit_hit = false;   // a picture of this module passed the limit: its later pictures are not tried again (they would cost the same every time)
int64_t g_turn_left = 0;        // the steps this pixel's loops with an exit may still take
bool g_turn_active = false;     // a pixel of a shader is being worked out (the budget counts only then)
// 1 while a pixel or a cell is worked out, 0 in the game: `ember_arr_get_NAME` reads 0 outside the array only then (a helper that the game calls as well keeps
// the language's own check there: a read outside the array stops the game as it always did)
int64_t n_in_px() { return g_turn_active ? 1 : 0; }
uint8_t* g_globals = nullptr;
ShaderDriverRunner g_runner = nullptr;
std::vector<ShadeCall> g_calls;
bool g_ready = false;   // g_calls is constructed (device_reset also runs during static initialisation, in another TU)
struct ReadyMark { ReadyMark() { g_ready = true; } } g_ready_mark;
bool g_host_draws = false;
bool g_state_host = false;               // the side that drew when the last tick ended: it holds the grids and the picture before (see shade_end_tick)
std::vector<ShadeCall> g_fills;          // the `fill` calls of this tick, in order, not yet worked out (the processor does it at the end of the tick, a chip draws them first)
bool g_any_grid = false;                 // some shader of the set fills a grid
int g_fills_logged = 0;
// The messages an author needs go to the cart's log (the page and the native program show it), once per cart and cause, with the shader's name and line.
std::set<std::string> g_said;
void shader_say(const std::string& cause, const ShaderEntry* se, const std::string& text) {
    if (!g_said.insert(cause).second) return;   // (the cause alone: the first shader it happens to is the one named)
    const std::string line = "shader" + (se ? " '" + se->name + "' (line " + std::to_string(se->loc.line) + ")" : std::string()) + ": " + text;
    std::fprintf(stderr, "console: %s\n", line.c_str());
    device_log_text(line);
}
std::shared_ptr<const LastPic> g_last;   // the picture shown at the end of the last tick (kept here only while the processor draws; a host that draws keeps it on the chip)
int g_last_epoch = 1;                    // goes up whenever the picture before is forgotten (a load, a hot swap, a reset): a host clears what it holds
bool g_any_last = false;                 // some shader of the set reads before()
int g_next_serial = 0;
int g_last_ticks = 0;                    // ticks that ended since the picture before was last forgotten (while the cart reads before())
bool g_over_logged = false;
bool g_picture_coarse = false, g_picture_cut = false, g_cost_logged = false;   // the work limit of one picture drew a call coarser / left one out (the host says so on the screen)
std::string g_stop_reason; int g_stop_line = 0, g_stop_for_label = 0;   // why the first pixel stopped (shade_note_stop)
bool g_cpu_stopped = false;   // a shader stopped on the CPU (too heavy for it): the picture says so

// the CPU version's results, valid until the next call or compaction
struct Resolved {
    bool valid = false;
    uint8_t fb[kFbBytes];
    uint8_t lp[kFbBytes];
};
Resolved g_res;
struct Effective {   // what call j drew: colour and light per pixel, for the pixels in its rectangle
    std::vector<uint8_t> idx, lvl;
    std::vector<uint16_t> dep;   // deep(): the pixel's view depth, 1/128 block; 65535 none
};
std::vector<Effective> g_eff;

void invalidate() { g_res.valid = false; g_eff.clear(); }

int64_t read_int(const uint8_t* p, uint32_t size, bool sgn) {
    switch (size) {
    case 1: { return sgn ? int64_t(int8_t(*p)) : int64_t(*p); }
    case 2: { uint16_t v; std::memcpy(&v, p, 2); return sgn ? int64_t(int16_t(v)) : int64_t(v); }
    case 4: { uint32_t v; std::memcpy(&v, p, 4); return sgn ? int64_t(int32_t(v)) : int64_t(v); }
    default: { int64_t v; std::memcpy(&v, p, 8); return v; }
    }
}

uint32_t gpu_view(const ShaderUniform& u, const uint8_t* p) {
    if (u.kind == 0) { uint32_t v; std::memcpy(&v, p, 4); return v; }
    if (u.kind == 2) return *p != 0 ? 1u : 0u;
    int64_t v = read_int(p, u.size, u.is_signed);
    if (v > INT32_MAX) v = u.is_signed ? INT32_MAX : int64_t(int32_t(uint32_t(std::min<int64_t>(v, UINT32_MAX))));
    if (v < INT32_MIN) v = INT32_MIN;
    return uint32_t(int32_t(v));
}

// hu/dz: the away planes (Device::hu), null when the picture is a snapshot. A pixel a sprite drew over a shader's land shows the sprite only where the
// sprite is nearer than the land (the same rule as the GPU's resolve pass).
void resolve_pixels(const uint8_t* fb, const uint8_t* lp, bool plane, size_t upto, uint8_t* o_idx, uint8_t* o_lvl, const uint8_t* hu = nullptr, const uint16_t* dz = nullptr) {
    for (int i = 0; i < kFbBytes; ++i) {
        int f = fb[i];
        if (f < kHoleBase && hu && hu[i] >= kHoleBase) {
            const size_t j = size_t(hu[i] - kHoleBase);
            if (j < upto && j < g_eff.size() && !g_eff[j].idx.empty()) {
                const ShadeCall& c = g_calls[j];
                const int x = i % kScreenW, y = i / kScreenW;
                const size_t k = size_t(y - c.y0) * size_t(c.x1 - c.x0) + size_t(x - c.x0);
                if (dz[i] >= g_eff[j].dep[k]) f = hu[i];   // the land is at least as near as the sprite: the land shows
            }
        }
        if (f < kHoleBase) {
            o_idx[i] = uint8_t(f);
            o_lvl[i] = plane ? lp[i] : 255;
            continue;
        }
        const size_t j = size_t(f - kHoleBase);
        if (j < upto && j < g_eff.size() && !g_eff[j].idx.empty()) {
            const ShadeCall& c = g_calls[j];
            const int x = i % kScreenW, y = i / kScreenW;
            const size_t k = size_t(y - c.y0) * size_t(c.x1 - c.x0) + size_t(x - c.x0);
            o_idx[i] = g_eff[j].idx[k];
            o_lvl[i] = g_eff[j].lvl[k];
        } else {
            o_idx[i] = 0;
            o_lvl[i] = 255;
        }
    }
}

// Runs the driver of call j for each of its pixels. The globals it reads are put back as they were at the call and restored.
void render_call(size_t j, const uint8_t* pic_idx, const uint8_t* pic_lvl) {
    const ShadeCall& c = g_calls[j];
    const ShaderEntry& se = g_set->list[size_t(c.shader)];
    Effective& e = g_eff[j];
    const int w = c.x1 - c.x0, h = c.y1 - c.y0;
    e.idx.assign(size_t(w) * size_t(h), 0);
    e.lvl.assign(size_t(w) * size_t(h), 255);
    e.dep.assign(size_t(w) * size_t(h), 65535);
    // swap the call's globals in
    std::vector<uint8_t> saved;
    size_t off = 0;
    for (const ShaderUniform& u : se.g.uniforms) {
        saved.insert(saved.end(), g_globals + u.off, g_globals + u.off + u.size);
        std::memcpy(g_globals + u.off, c.raw.data() + off, u.size);
        off += u.size;
    }
    const uint8_t* save_pic = g_pic;
    const int save_cx = g_pic_cam_x, save_cy = g_pic_cam_y;
    const int64_t save_frame = g_frame;
    g_vcam = c.has_vcam ? c.vcam : nullptr;
    g_vaim = c.has_vcam ? c.aim : nullptr;
    vox::set_frame(c.has_vcam && c.endless ? c.vend : nullptr);
    vox::sun_set_view(c.has_vcam ? &c.sun : nullptr);
    const LastPic* save_last = g_last_cur;
    g_last_cur = c.last.get();
    g_pic = pic_idx;
    g_pic_cam_x = c.cam_x;
    g_pic_cam_y = c.cam_y;
    g_frame = c.frame;
    bool reported = false;
    int fails_in_a_row = 0;
    std::vector<int64_t> row_v(size_t(w), 0);   // the value of each column in the last row worked out (a pixel of w x h takes the value at its corner)
    int64_t last_v = 0;
    for (int y = c.y0; y < c.y1 && fails_in_a_row < 8 && g_picture_units_left > 0; ++y)   // a shader that stops on its first pixels stops on all of them: do not burn the budget 23,040 times
        for (int x = c.x0; x < c.x1 && fails_in_a_row < 8 && g_picture_units_left > 0; ++x) {
            const bool new_row = y == c.y0 || y % c.ph == 0, new_col = x == c.x0 || x % c.pw == 0;
            g_px_x = float(x - x % c.pw + c.cam_x);
            g_px_y = float(y - y % c.ph + c.cam_y);
            int64_t v = 0;
            bool ok = true;
            if (new_row && new_col) { g_stop_reason.clear(); g_stop_line = 0; g_turn_left = kShaderTurnBudget; g_turn_active = true; int64_t used = 0; ok = g_runner && g_runner(se.drv_slot, &v, &used); g_turn_active = false; last_v = v; g_picture_units_left -= used; }
            else if (new_row) v = last_v;
            else v = row_v[size_t(x - c.x0)];
            if (new_row) row_v[size_t(x - c.x0)] = v;
            const size_t k = size_t(y - c.y0) * size_t(w) + size_t(x - c.x0);
            fails_in_a_row = ok ? 0 : fails_in_a_row + 1;
            if (!ok) {
                v = 0;
                g_cpu_stopped = true;
                if (!reported) {
                    reported = true;
                    if (g_stop_lines_logged < kStopLinesPerModule && ++g_stop_lines_logged > 0)   // the screen says it in every picture, the log a few times
                    shader_say("stop" + std::to_string(g_stop_line) + g_stop_reason, &se, "stopped on the CPU at pixel " + std::to_string(x) + "," + std::to_string(y) + (g_stop_line > 0 ? " (line " + std::to_string(g_stop_line) + ": " + g_stop_reason + ")" : std::string()) + ": its pixel is colour 0");
                    g_stop_for_label = g_stop_reason.find("budget") == std::string::npos && g_stop_line > 0 ? g_stop_line : 0;
                }
            }
            if (v < 0) {
                if (pic_idx) { e.idx[k] = pic_idx[y * kScreenW + x]; e.lvl[k] = pic_lvl[y * kScreenW + x]; }
                continue;
            }
            e.idx[k] = c.pal[v & 15];
            if (se.g.uses_deep) { const int dp = int((v >> 16) & 32767); e.dep[k] = dp == 0 ? 65535 : uint16_t(dp - 1); }
            const int lb = int((v >> 8) & 127);
            e.lvl[k] = lb > 0 ? uint8_t(lb - 1) : uint8_t(c.dl);
        }
    if (g_picture_units_left <= 0) {   // the work limit of the picture: what is left of it is colour 0
        if (!g_picture_limit_hit) shader_say("heavy", &se, "and the others of this picture are too heavy for the processor: the rest of the picture is colour 0, and the cart's later pictures are drawn without shaders");
        g_picture_limit_hit = true;
        g_cpu_stopped = true;
    }
    g_vcam = nullptr;
    g_vaim = nullptr;
    vox::set_frame(nullptr);
    vox::sun_set_view(nullptr);
    g_last_cur = save_last;
    g_pic = save_pic;
    g_pic_cam_x = save_cx;
    g_pic_cam_y = save_cy;
    g_frame = save_frame;
    off = 0;
    size_t so = 0;
    for (const ShaderUniform& u : se.g.uniforms) {
        std::memcpy(g_globals + u.off, saved.data() + so, u.size);
        so += u.size;
        off += u.size;
    }
}

// The processor's version of fill: every fill of the tick in order, each over all its cells (the same function the chip draws, the same 32 bits a cell).
void run_fills() {
    g_fill_units_used = 0;
    if (g_fills.empty()) return;
    g_picture_units_left = g_picture_limit_hit ? 0 : kShaderPictureUnits;
    for (const ShadeCall& c : g_fills) {
        const ShaderEntry& se = g_set->list[size_t(c.shader)];
        GridBuf& gb = g_grids[size_t(se.grid)];
        gb.nxt.assign(gb.cur.size(), 0);
        std::vector<uint8_t> saved;
        for (const ShaderUniform& u : se.g.uniforms) saved.insert(saved.end(), g_globals + u.off, g_globals + u.off + u.size);
        size_t off = 0;
        for (const ShaderUniform& u : se.g.uniforms) { std::memcpy(g_globals + u.off, c.raw.data() + off, u.size); off += u.size; }
        const int64_t save_frame = g_frame;
        g_frame = c.frame;
        const uint8_t* save_pic = g_pic;
        g_pic = nullptr;
        bool reported = false;
        int fails = 0;
        bool whole = true;
        for (int y = 0; y < gb.h && fails < 8 && g_picture_units_left > 0; ++y)
            for (int x = 0; x < gb.w && fails < 8 && g_picture_units_left > 0; ++x) {
                g_px_x = float(x);
                g_px_y = float(y);
                int64_t v = 0, used = 0;
                g_stop_reason.clear(); g_stop_line = 0; g_turn_left = kShaderTurnBudget; g_turn_active = true;
                const bool ok = g_runner && g_runner(se.drv_slot, &v, &used);
                g_turn_active = false;
                g_picture_units_left -= used + kFillCellUnits;
                fails = ok ? 0 : fails + 1;
                if (!ok) {
                    v = 0;
                    if (!reported) {
                        reported = true;
                        if (g_stop_lines_logged < kStopLinesPerModule && ++g_stop_lines_logged > 0)
                            shader_say("gstop" + std::to_string(g_stop_line) + g_stop_reason, &se, "grid shader stopped on the CPU at cell " + std::to_string(x) + "," + std::to_string(y) + (g_stop_line > 0 ? " (line " + std::to_string(g_stop_line) + ": " + g_stop_reason + ")" : std::string()) + ": its cell is 0");
                    }
                }
                gb.nxt[size_t(y) * size_t(gb.w) + size_t(x)] = uint32_t(v);
            }
        if (fails >= 8 && g_stop_lines_logged < kStopLinesPerModule && ++g_stop_lines_logged > 0)   // the loops give up after eight stops in a row: every cell after them stays 0
            shader_say("eight", &se, "grid shader stopped on eight cells in a row: the rest of the grid is 0");
        if (g_picture_units_left <= 0) {   // the work limit: this fill stops where it was, the grid keeps what it held and the cart's later fills are not tried
            whole = false;
            if (!g_picture_limit_hit) shader_say("heavygrid", &se, "grid shader and the others of this picture are too heavy for the processor: the grid stays as it was, and the cart's later pictures are not worked out");
            g_picture_limit_hit = true;
            g_cpu_stopped = true;
        }
        g_fill_units_used = g_picture_limit_hit ? kShaderPictureUnits : kShaderPictureUnits - std::max<int64_t>(g_picture_units_left, 0);
        g_pic = save_pic;
        g_frame = save_frame;
        size_t so = 0;
        for (const ShaderUniform& u : se.g.uniforms) { std::memcpy(g_globals + u.off, saved.data() + so, u.size); so += u.size; }
        if (whole) std::swap(gb.cur, gb.nxt);
        if (!whole) break;
    }
    g_fills.clear();
    invalidate();   // the pictures that read a grid are drawn again from the new cells
}

void resolve_cpu() {
    if (g_res.valid) return;
    Device& d = device();
    g_eff.assign(g_calls.size(), Effective{});
    g_cpu_stopped = false; g_stop_for_label = 0;
    g_picture_units_left = g_picture_limit_hit ? 0 : kShaderPictureUnits - g_fill_units_used;
    std::vector<uint8_t> pic_idx(kFbBytes), pic_lvl(kFbBytes);
    for (size_t j = 0; j < g_calls.size(); ++j) {
        const ShadeCall& c = g_calls[j];
        const ShaderEntry& se = g_set->list[size_t(c.shader)];
        if (se.needs_pic && !c.snap_fb.empty()) {
            resolve_pixels(c.snap_fb.data(), c.snap_lp.empty() ? nullptr : c.snap_lp.data(), c.plane, j, pic_idx.data(), pic_lvl.data());
            render_call(j, pic_idx.data(), pic_lvl.data());
        } else {
            render_call(j, nullptr, nullptr);
        }
    }
    std::vector<uint8_t> idx(kFbBytes), lvl(kFbBytes);
    resolve_pixels(d.fb, d.lp, d.disp[2] != 0, g_calls.size(), idx.data(), lvl.data(), d.away_used ? d.hu : nullptr, d.away_used ? d.dz : nullptr);
    std::memcpy(g_res.fb, idx.data(), kFbBytes);
    std::memcpy(g_res.lp, lvl.data(), kFbBytes);
    // a shader too heavy for the CPU leaves colour 0 where it should be: say why, on the screen
    // (a pixel that stopped for a mistake in the shader itself, an index outside an array or a division by zero, is not a chip's work: the line is named)
    if (g_cpu_stopped) device_label(g_res.fb, g_res.lp, g_stop_for_label > 0 ? ("A SHADER STOPPED AT LINE " + std::to_string(g_stop_for_label)).c_str() : "THIS CART NEEDS A GRAPHICS CHIP", 4, 4);
    g_res.valid = true;
}

extern "C" {
int64_t n_shade_rect(int64_t x, int64_t y, int64_t w, int64_t h) {
    x = std::min<int64_t>(std::max<int64_t>(x, -4096), 4096);
    y = std::min<int64_t>(std::max<int64_t>(y, -4096), 4096);
    w = std::min<int64_t>(std::max<int64_t>(w, 0), 4096);
    h = std::min<int64_t>(std::max<int64_t>(h, 0), 4096);
    return int64_t((uint64_t(x + 32768) & 0xffff) | ((uint64_t(y + 32768) & 0xffff) << 16) | ((uint64_t(w) & 0xffff) << 32) |
                   ((uint64_t(h) & 0xffff) << 48));
}

int64_t n_turn(int64_t k) {   // the CPU twin of `e_left -= cost; if (e_left < 0) break;` (plan 10.1)
    if (!g_turn_active) return 0;   // a function a shader reaches can also run in the game, where nothing counts: the budget is the pixel's
    if (k < 0 || size_t(k) >= g_turn_cost.size()) return 1;
    g_turn_left -= g_turn_cost[size_t(k)];
    return g_turn_left < 0 ? 1 : 0;
}

void n_shade(int64_t rect, int64_t idx) {
    Device& d = device();
    if (!g_set || idx < 0 || size_t(idx) >= g_set->list.size()) return;
    const int rx = int((uint64_t(rect) & 0xffff)) - 32768, ry = int((uint64_t(rect) >> 16) & 0xffff) - 32768;
    const int rw = int((uint64_t(rect) >> 32) & 0xffff), rh = int((uint64_t(rect) >> 48) & 0xffff);
    const int64_t x0 = std::max<int64_t>(int64_t(rx) - d.cam_x, 0), y0 = std::max<int64_t>(int64_t(ry) - d.cam_y, 0);
    const int64_t x1 = std::min<int64_t>(int64_t(rx) + rw - d.cam_x, kScreenW), y1 = std::min<int64_t>(int64_t(ry) + rh - d.cam_y, kScreenH);
    device_charge((int64_t(rw) * rh) / 16 + 64);   // the same on every machine (2.7)
    if (x1 <= x0 || y1 <= y0) return;
    if (g_calls.size() >= size_t(kMaxShadeCalls)) {
        shade_compact();
        if (g_calls.size() >= size_t(kMaxShadeCalls)) {
            if (!g_over_logged) {
                g_over_logged = true;
                shader_say("over", &g_set->list[size_t(idx)], "more than " + std::to_string(kMaxShadeCalls) + " shade calls in one picture: the later ones draw nothing (a shader that reads the picture and a cart that never clears it with `cls` build each tick on the one before: after 8 ticks nothing more can be kept)");
            }
            return;
        }
    }
    if (g_set->list[size_t(idx)].twin >= 0 && vox::state().endless) idx = g_set->list[size_t(idx)].twin;   // the text for a window: its places are counted from home
    const ShaderEntry& se = g_set->list[size_t(idx)];
    if (se.g.uses_lit && !d.disp[2]) {   // like the first light(): the plane starts all ambient
        std::memset(d.lp, 255, sizeof d.lp);
        d.disp[2] = 1;
    }
    ShadeCall c;
    c.shader = int(idx);
    c.x0 = int(x0); c.y0 = int(y0); c.x1 = int(x1); c.y1 = int(y1);
    c.pw = se.pw; c.ph = se.ph;
    {   // the work of one picture, counted (plan 10.1): all calls together stay under kShaderFrameCostLimit; what goes over is drawn in pixels of 2 x 2, else left out
        // (a shader with vox_see has the engine's walk drawn for the whole screen before it, however small its rectangle: that walk is counted, or eight
        //  small rectangles would cost a chip eight whole walks and the sum would not see them)
        auto work = [](const ShaderEntry& e, int w, int h, int pw, int ph) {
            const int64_t cells = int64_t((w + pw - 1) / pw) * ((h + ph - 1) / ph);
            const int64_t walk = e.g.uses_see ? std::max<int64_t>(int64_t(kScreenW) * kScreenH - cells, 0) * 12000 : 0;
            return cells * std::max<int64_t>(e.g.cost, 1) + walk;
        };
        // the calls that still show once this one is drawn are the pictures the chip works out (the others are dropped at the end of the tick)
        std::vector<char> live(g_calls.size() + 1, 0);
        if (!g_calls.empty()) {   // (the first call of a picture has none before it to look for)
            std::vector<uint8_t> tmp(d.fb, d.fb + kFbBytes);
            for (int y = c.y0; y < c.y1; ++y) std::memset(tmp.data() + y * kScreenW + c.x0, uint8_t(kHoleBase + int(g_calls.size())), size_t(c.x1 - c.x0));
            scan::mark_live(tmp.data(), g_calls.size(), live.data());
            if (d.away_used) scan::mark_live(d.hu, g_calls.size(), live.data());
            for (size_t j = g_calls.size(); j-- > 0;)
                if (live[j] && !g_calls[j].snap_fb.empty()) scan::mark_live(g_calls[j].snap_fb.data(), j, live.data());
        }
        int64_t sum = 0;
        for (size_t j = 0; j < g_calls.size(); ++j) {
            const ShadeCall& o = g_calls[j];
            if (live[j]) sum += work(g_set->list[size_t(o.shader)], o.x1 - o.x0, o.y1 - o.y0, o.pw, o.ph);
        }
        const int w = c.x1 - c.x0, h = c.y1 - c.y0;
        int64_t mine = work(se, w, h, c.pw, c.ph);
        if (sum + mine > kShaderFrameCostLimit && (c.pw < 2 || c.ph < 2)) {
            c.pw = std::max(c.pw, 2); c.ph = std::max(c.ph, 2);
            mine = work(se, w, h, c.pw, c.ph);
            if (sum + mine <= kShaderFrameCostLimit) {
                shader_say("coarse", &se, "drawn in pixels of " + std::to_string(c.pw) + " x " + std::to_string(c.ph) + ", the picture may take " + std::to_string((long long)((sum + mine) / 1000000)) + " ms");
                g_picture_coarse = true;
                g_cost_logged = true;
            }
        }
        if (sum + mine > kShaderFrameCostLimit) {
            shader_say("cut", &se, "left out: the pictures of this tick may take " + std::to_string((long long)((sum + mine) / 1000000)) + " ms, the limit is " + std::to_string((long long)(kShaderFrameCostLimit / 1000000)) + " ms");
            g_picture_cut = true;
            g_cost_logged = true;
            return;
        }
    }
    c.cam_x = int(d.cam_x); c.cam_y = int(d.cam_y);
    c.frame = d.frame_no;
    c.plane = d.disp[2] != 0;
    c.dl = c.plane ? d.dl : 255;
    std::memcpy(c.pal, d.palmap, 16);
    for (const ShaderUniform& u : se.g.uniforms) {
        const uint8_t* p = g_globals + u.off;
        c.raw.insert(c.raw.end(), p, p + u.size);
        c.u32.push_back(gpu_view(u, p));
    }
    if (se.g.uses_skin) vox::want_skin();
    if (se.g.uses_vox) {
        c.has_vcam = true;
        vox::camera(c.vcam);
        c.endless = vox::state().endless;
        if (c.endless) { vox::end_frame(c.vend); std::memcpy(c.vend0, c.vend, sizeof c.vend); c.eye_x = vox::state().cx; c.eye_z = vox::state().cz; }
        if (g_aim_on) vox::aim(c.vcam, c.aim);
        c.sun = vox::sun_view();
    }
    c.serial = ++g_next_serial;
    if (se.g.reads_last) c.last = g_last;
    if (se.needs_pic) {
        c.snap_fb.assign(d.fb, d.fb + kFbBytes);
        if (c.plane) c.snap_lp.assign(d.lp, d.lp + kFbBytes);
        if (!se.g.reads_pict && !se.g.can_leave) {
            // The shader never says -1, it only returns a number that may turn out negative: it keeps what the game drew under it in this tick. The calls of
            // earlier ticks (a cart that never clears its screen) count as colour 0 here: kept, they would pile up to eight, and a chip would draw them all
            // in every picture (a plain colour effect fell from 61 to 47 pictures a second on the RK3326).
            int remap[256];
            bool old = false;
            for (int i = 0; i < 256; ++i) remap[i] = i;
            for (size_t j = 0; j < g_calls.size(); ++j)
                if (g_calls[j].frame != c.frame) { remap[kHoleBase + int(j)] = 0; old = true; }
            if (old) for (uint8_t& px : c.snap_fb) px = uint8_t(remap[px]);
        }
    }
    const uint8_t hole = uint8_t(kHoleBase + int(g_calls.size()));
    for (int y = c.y0; y < c.y1; ++y) {
        std::memset(d.fb + y * kScreenW + c.x0, hole, size_t(c.x1 - c.x0));
        if (d.away_used) std::memset(d.hu + y * kScreenW + c.x0, 0, size_t(c.x1 - c.x0));   // a new call covers what a sprite waited on
        if (c.plane) std::memset(d.lp + y * kScreenW + c.x0, 255, size_t(c.x1 - c.x0));
    }
    g_calls.push_back(std::move(c));
    invalidate();
}

// fill(grid) (plan 10.12): the grid's shader is worked out over every cell, after this tick (on the processor at its end, on a chip before the picture is drawn); a
// shader that reads the grid then sees the result, and the grid's own shader sees what it held before. The grids of a cart keep their cells between ticks.
void n_fill(int64_t idx) {
    Device& d = device();
    if (!g_set || idx < 0 || size_t(idx) >= g_set->list.size()) return;
    const ShaderEntry& se = g_set->list[size_t(idx)];
    if (se.grid < 0 || size_t(se.grid) >= g_grids.size()) return;
    if (g_fills.size() >= size_t(kMaxShadeCalls)) {
        if (g_fills_logged++ < 4) shader_say("fillover", &se, "more than " + std::to_string(kMaxShadeCalls) + " fill calls in one picture: the later ones do nothing");
        return;
    }
    int64_t sum = 0;   // the work of all fills of one picture, counted like the shade calls' (plan 10.1): over the limit, the fill is left out
    for (const ShadeCall& o : g_fills) { const ShaderEntry& oe = g_set->list[size_t(o.shader)]; sum += int64_t(oe.gw) * oe.gh * std::max<int64_t>(oe.g.cost, 1); }
    if (sum + int64_t(se.gw) * se.gh * std::max<int64_t>(se.g.cost, 1) > kShaderFrameCostLimit) {
        shader_say("fillcut", &se, "`fill` is left out: the fills of this tick may take " + std::to_string((long long)((sum + int64_t(se.gw) * se.gh * std::max<int64_t>(se.g.cost, 1)) / 1000000)) + " ms, the limit is " + std::to_string((long long)(kShaderFrameCostLimit / 1000000)) + " ms");
        g_picture_cut = true;
        g_cost_logged = true;
        return;
    }
    device_charge((int64_t(se.gw) * se.gh) / 16 + 64);
    ShadeCall c;
    c.shader = int(idx);
    c.frame = d.frame_no;
    for (const ShaderUniform& u : se.g.uniforms) {
        const uint8_t* p = g_globals + u.off;
        c.raw.insert(c.raw.end(), p, p + u.size);
        c.u32.push_back(gpu_view(u, p));
    }
    c.serial = ++g_next_serial;
    g_fills.push_back(std::move(c));
}
}

}  // namespace

void shade_note_stop(const std::string& reason, int line) { g_stop_reason = reason; g_stop_line = line; }

void shade_install(const ShaderSet* set, uint8_t* globals, ShaderDriverRunner runner) {
    Device& d = device();
    if (!g_calls.empty())   // a hot swap: the old module's pictures are gone with it
        for (int i = 0; i < kFbBytes; ++i)
            if (d.fb[i] >= kHoleBase) d.fb[i] = 0;
    std::memset(d.hu, 0, sizeof d.hu);
    g_calls.clear();
    invalidate();
    g_set = (set && !set->list.empty()) ? set : nullptr;
    g_last.reset();
    ++g_last_epoch;
    g_last_ticks = 0;
    g_any_last = false;
    if (g_set) for (const ShaderEntry& e : g_set->list) g_any_last = g_any_last || e.g.reads_last;
    g_fills.clear();
    g_grids.clear();
    g_any_grid = false;
    g_state_host = g_host_draws;
    if (g_set)
        for (const ShaderEntry& e : g_set->list)
            if (e.grid >= 0) {
                if (size_t(e.grid) >= g_grids.size()) g_grids.resize(size_t(e.grid) + 1);
                GridBuf& gb = g_grids[size_t(e.grid)];
                gb.w = e.gw; gb.h = e.gh;
                gb.cur.assign(size_t(e.gw) * size_t(e.gh), 0);
                gb.nxt.clear();
                g_any_grid = true;
            }
    g_fills_logged = 0;
    g_turn_cost = g_set ? g_set->turn_cost : std::vector<int>();
    g_globals = globals;
    g_runner = runner;
    g_over_logged = false;
    g_picture_limit_hit = false;
    g_fill_units_used = 0;
    g_stop_lines_logged = 0;
    g_cost_logged = false;
    g_said.clear();
}

// The picture before is forgotten, and so is what the live calls saw of it: they are drawn again from an empty picture (a host that lost its graphics context
// does this, so that the chip and the processor go on from the same nothing).
void shade_forget_last() {
    g_state_host = g_host_draws;
    for (GridBuf& gb : g_grids) std::fill(gb.cur.begin(), gb.cur.end(), 0u);   // the chip's copies of the grids are gone too: both sides go on from zero
    g_fills.clear();
    g_last.reset();
    ++g_last_epoch;
    g_last_ticks = 0;
    if (!g_ready) return;
    for (ShadeCall& c : g_calls) c.last.reset();
    invalidate();
}

// What the staged words of the walks remember (direction, place, hit, light): a game that starts finds them as after the console was switched on, never as the game before left them.
void words_clear() {
    for (float* p : {g_vdir, g_vfrom, g_cfrom, g_cdir, g_vl, g_sun_n}) p[0] = p[1] = p[2] = 0.0f;
    g_vdir[2] = g_cdir[1] = g_sun_n[1] = 1.0f;
    g_vuv[0] = g_vuv[1] = g_vfar = g_vt0 = 0.0f;
    g_vgroups = 48;
    g_vhit = vox::WalkHit();
}
void shade_clear() {
    if (!g_ready) return;
    words_clear();
    g_state_host = g_host_draws;
    for (GridBuf& gb : g_grids) std::fill(gb.cur.begin(), gb.cur.end(), 0u);
    g_fills.clear();
    g_last.reset();
    ++g_last_epoch;
    g_last_ticks = 0;
    g_calls.clear();
    invalidate();
    g_over_logged = false;
    g_cost_logged = false;
}

void shade_compact() {
    if (g_calls.empty()) return;
    Device& d = device();
    // a call is alive when a pixel shows it, or when a living call's snapshot of the picture has its pixels in it
    std::vector<char> live(g_calls.size(), 0);
    scan::mark_live(d.fb, live.size(), live.data());
    if (d.away_used) scan::mark_live(d.hu, live.size(), live.data());
    for (size_t j = g_calls.size(); j-- > 0;)
        if (live[j] && !g_calls[j].snap_fb.empty()) scan::mark_live(g_calls[j].snap_fb.data(), j, live.data());
    int remap[256];
    for (int& r : remap) r = 0;
    std::vector<ShadeCall> keep;
    for (size_t j = 0; j < g_calls.size(); ++j)
        if (live[j]) {
            remap[kHoleBase + int(j)] = kHoleBase + int(keep.size());
            keep.push_back(std::move(g_calls[j]));
        }
    const bool changed = keep.size() != g_calls.size();   // the calls were moved into `keep` above: they go back either way
    if (changed) {
        scan::remap_px(d.fb, remap);
        scan::remap_px(d.hu, remap);
        for (ShadeCall& c : keep)
            if (!c.snap_fb.empty()) scan::remap_px(c.snap_fb.data(), remap);
    }
    g_calls = std::move(keep);
    if (changed) invalidate();
    g_over_logged = false;
}

// After a tick (and shade_compact): a cart that reads before() has the picture of this tick kept for the next. On the processor it is worked out now (every tick,
// whether or not it is asked for); a host that draws keeps it on the chip.

void shade_end_tick() {
    if (!g_set) return;
    // Another side draws than when the tick before ended (the chip went away, or came): the grids and the picture before of the old side are not the new side's,
    // so both go on from nothing. Asked here and not in ec_shade_host: a host that hands the picture to the core for a while with no tick in between (a pause
    // screen over the game) and takes it back keeps what its chip holds. The fills of this tick stay: they are the first on the new side.
    if (g_state_host != g_host_draws) {
        g_state_host = g_host_draws;
        if (g_any_grid || g_any_last) {
            std::vector<ShadeCall> fills = std::move(g_fills);
            shade_forget_last();
            g_fills = std::move(fills);
        }
    }
    if (g_any_grid && !g_host_draws) run_fills();   // the grids are worked out every tick, whether or not a picture is asked for
    if (!g_any_last) return;
    ++g_last_ticks;
    if (g_host_draws) { g_last.reset(); return; }
    Device& d = device();
    auto p = std::make_shared<LastPic>();
    const uint8_t* fb = shade_visible_fb();
    const uint8_t* lp = shade_visible_lp();
    std::memcpy(p->idx, fb, kFbBytes);
    if (d.disp[2]) std::memcpy(p->lvl, lp, kFbBytes);
    else std::memset(p->lvl, 255, kFbBytes);
    g_last = std::move(p);
}

bool shade_host_draws() { return g_host_draws; }

namespace vox {
void shade_limit_ready(uint32_t gen) {
    if (!g_ready || g_vox_knob[7] == 1) return;
    for (ShadeCall& c : g_calls)
        if (c.has_vcam && c.endless) { std::memcpy(c.vend, c.vend0, sizeof c.vend); end_limit(c.vend, c.eye_x, c.eye_z, gen); }
}
}  // namespace vox

const uint8_t* shade_visible_fb() {
    if (g_calls.empty() || g_host_draws || !g_set) return device().fb;
    resolve_cpu();
    return g_res.fb;
}
const uint8_t* shade_visible_lp() {
    if (g_calls.empty() || g_host_draws || !g_set) return device().lp;
    resolve_cpu();
    return g_res.lp;
}

// =========================================================================================== natives
void register_shader_natives(std::unordered_map<std::string, NativeSig>& m) {
    BindingBuilder b;
    const Type I = type_i64(), F = type_f32(), V = type_void();
    b.add("__shade_rect", I, {I, I, I, I}, (void*)&n_shade_rect);
    b.add("__shade", V, {I, I}, (void*)&n_shade);
    b.add("__turn", I, {I}, (void*)&n_turn);
    b.add("__lit", I, {I, I}, (void*)&n_lit);
    b.add("__bits", I, {I}, (void*)&n_bits);
    b.add("__low_bit", I, {I}, (void*)&n_low_bit);
    b.add("__hash2", I, {I, I}, (void*)&n_hash2);
    b.add("__hash3", I, {I, I, I}, (void*)&n_hash3);
    b.add("__noise2", F, {F, F}, (void*)&n_noise2);
    b.add("__noise3", F, {F, F, F}, (void*)&n_noise3);
    b.add("__perlin2", F, {F, F}, (void*)&n_perlin2);
    b.add("__perlin3", F, {F, F, F}, (void*)&n_perlin3);
    b.add("__layers2n", F, {F, F, F}, (void*)&n_layers2n);
    b.add("__layers3n1", F, {F, F, F}, (void*)&n_layers3<1, 1>); b.add("__layers3n2", F, {F, F, F}, (void*)&n_layers3<2, 1>);
    b.add("__layers3n3", F, {F, F, F}, (void*)&n_layers3<3, 1>); b.add("__layers3n4", F, {F, F, F}, (void*)&n_layers3<4, 1>);
    b.add("__layers3n5", F, {F, F, F}, (void*)&n_layers3<5, 1>); b.add("__layers3n6", F, {F, F, F}, (void*)&n_layers3<6, 1>);
    b.add("__layers3p1", F, {F, F, F}, (void*)&n_layers3<1, 3>); b.add("__layers3p2", F, {F, F, F}, (void*)&n_layers3<2, 3>);
    b.add("__layers3p3", F, {F, F, F}, (void*)&n_layers3<3, 3>); b.add("__layers3p4", F, {F, F, F}, (void*)&n_layers3<4, 3>);
    b.add("__layers3p5", F, {F, F, F}, (void*)&n_layers3<5, 3>); b.add("__layers3p6", F, {F, F, F}, (void*)&n_layers3<6, 3>);
    b.add("__layers2p", F, {F, F, F}, (void*)&n_layers2p);
    b.add("__hills", I, {I, I, I, I}, (void*)&n_hills);
    b.add("__hills3", I, {I, I, I, I}, (void*)&n_hills3);
    b.add("__vox_get", I, {I, I, I}, (void*)&n_vox_get);
    b.add("__vox_dim", I, {I}, (void*)&n_vox_dim);
    b.add("__vox_top", I, {I, I}, (void*)&n_vox_top);
    b.add("__vox_run", I, {I, I, I}, (void*)&n_vox_run);
    b.add("__vox_cam", F, {I}, (void*)&n_vox_cam);
    b.add("__vox_home", I, {I}, (void*)&n_vox_home);
    b.add("__vox_dir", F, {F, F, F}, (void*)&n_vox_dir);
    b.add("__vox_from", F, {F, F, F}, (void*)&n_vox_from);
    b.add("__vox_uv", F, {F, F}, (void*)&n_vox_uv);
    b.add("__vox_far", F, {F}, (void*)&n_vox_far);
    b.add("__vox_dirc", F, {I}, (void*)&n_vox_dirc);
    b.add("__vox_walk", I, {F}, (void*)&n_vox_walk);
    b.add("__vox_seefar", I, {F, F, F}, (void*)&n_vox_seefar);
    b.add("__vox_start", F, {F, F}, (void*)&n_vox_start);
    b.add("__vox_h", F, {I}, (void*)&n_vox_h);
    b.add("__vox_hi", I, {I}, (void*)&n_vox_hi);
    b.add("__vox_clear", F, {F}, (void*)&n_vox_clear);
    b.add("__vox_cfrom", F, {F, F, F}, (void*)&n_vox_cfrom);
    b.add("__vox_cdir", F, {F, F, F}, (void*)&n_vox_cdir);
    b.add("__vox_l3", I, {I, I, I}, (void*)&n_vox_l3);
    b.add("__vox_l", F, {I}, (void*)&n_vox_l);
    b.add("__vox_kind", I, {I}, (void*)&n_vox_kind);
    b.add("__vox_paint", I, {I, I}, (void*)&n_vox_paint);
    b.add("__vox_main", I, {I, I}, (void*)&n_vox_main);
    b.add("__vox_skin", I, {I, I, I, I}, (void*)&n_vox_skin);
    b.add("__vox_sunn", F, {F, F, F}, (void*)&n_vox_sunn);
    b.add("__vox_sunlit", F, {F, F, F}, (void*)&n_vox_sunlit);
    b.add("__vox_sky", F, {I}, (void*)&n_vox_sky);
    b.add("__vox_lamp", F, {I}, (void*)&n_vox_lamp);
    b.add("__frame", I, {}, (void*)&n_frame);
    b.add("__dither", F, {F, F}, (void*)&n_dither);
    b.add("__spget", I, {I, I}, (void*)&n_spget);
    b.add("__gget_i", I, {I, I, I}, (void*)&n_gget_i);
    b.add("__gget_f", F, {I, I, I}, (void*)&n_gget_f);
    b.add("__fbits", I, {F}, (void*)&n_fbits);
    b.add("__fill", V, {I}, (void*)&n_fill);
    b.add("__before", I, {I, I}, (void*)&n_before);
    b.add("__before_light", I, {I, I}, (void*)&n_before_light);
    b.add("__in_px", I, {}, (void*)&n_in_px);
    b.add("__px_x", F, {}, (void*)&n_px_x);
    b.add("__px_y", F, {}, (void*)&n_px_y);
    b.add("__sin", F, {F}, (void*)&n_sin);
    b.add("__cos", F, {F}, (void*)&n_cos);
    b.add("__tan", F, {F}, (void*)&n_tan);
    b.add("__atan2", F, {F, F}, (void*)&n_atan2);
    b.add("__exp", F, {F}, (void*)&n_exp);
    b.add("__log", F, {F}, (void*)&n_log);
    b.add("__pow", F, {F, F}, (void*)&n_pow);
    b.add("__fract", F, {F}, (void*)&n_fract);
    b.add("__sat", F, {F}, (void*)&n_sat);
    b.add("__g32", I, {I}, (void*)&n_g32);
    b.add("__zdiv", I, {I, I}, (void*)&n_zdiv);
    b.add("__zmod", I, {I, I}, (void*)&n_zmod);
    // the type-dispatched ones: sema picks min_f32 / min_i64 by the arguments (see the `__min` hook in sema.cpp); these
    // entries make the names exist
    b.add("__min", I, {I, I}, (void*)&n_lit);
    b.add("__max", I, {I, I}, (void*)&n_lit);
    b.add("__clamp", I, {I, I, I}, (void*)&n_lit);
    b.add("__abs", I, {I}, (void*)&n_frame);
    NativeTable t = b.build();
    for (auto& kv : t.natives) m[kv.first] = std::move(kv.second);
}


// =========================================================================================== the ABI for hosts that draw shaders
namespace {
int g_serial = 0;
const ShaderEntry* shader_at(int k) {
    return (g_set && k >= 0 && size_t(k) < g_set->list.size()) ? &g_set->list[size_t(k)] : nullptr;
}
constexpr int kFillBase = 1 << 20;   // ec_shade_info(kFillBase + i, ...) and the other per-call functions answer for fill call i (plan 10.12)
const ShadeCall* call_at(int i) {
    if (i >= kFillBase) return (size_t(i - kFillBase) < g_fills.size()) ? &g_fills[size_t(i - kFillBase)] : nullptr;
    return (i >= 0 && size_t(i) < g_calls.size()) ? &g_calls[size_t(i)] : nullptr;
}
}  // namespace

}  // namespace ember::console

using namespace ember::console;

EC_API void ec_shade_host(int on) { g_host_draws = on != 0; }   // (what the other side held is forgotten when the next tick ends on the new side: shade_end_tick)
EC_API int ec_shader_count(void) { return g_set ? int(g_set->list.size()) : 0; }
EC_API const char* ec_shader_glsl(int k) { const ShaderEntry* s = shader_at(k); return s ? s->g.glsl.c_str() : ""; }
EC_API int ec_shader_glsl_len(int k) { const ShaderEntry* s = shader_at(k); return s ? int(s->g.glsl.size()) : 0; }
// 0 uniform count, 1 flags (1 reads the picture, 2 can leave a pixel, 4 uses lit, 8 uses frame, 16 reads `vox`, 32 deep, 64 reads before(): the picture of the tick before), 2 and 3 the hash (low, high 32 bits), 4 cost ns,
// 5 size (steps, written out in full), 6 7 the pixel's width and height (`@shader(w, h)`)
EC_API int ec_shader_info(int k, int which) {
    const ShaderEntry* s = shader_at(k);
    if (!s) return 0;
    switch (which) {
    case 0: return int(s->g.uniforms.size());
    case 1: return (s->g.reads_pict ? 1 : 0) | (s->g.can_leave ? 2 : 0) | (s->g.uses_lit ? 4 : 0) | (s->g.uses_frame ? 8 : 0) | (s->g.uses_vox ? 16 : 0) | (s->g.uses_deep ? 32 : 0) | (s->g.reads_last ? 64 : 0);
    case 2: return int(uint32_t(s->hash));
    case 3: return int(uint32_t(s->hash >> 32));
    case 4: return int(s->g.cost);
    case 5: return int(std::min<int64_t>(s->g.size, INT32_MAX));   // the program written out in full, in steps
    case 6: return s->pw;                                          // `@shader(w, h)`: the pixel's width and height in screen pixels
    case 7: return s->ph;
    case 10: return s->grid;                                       // the grid this shader fills (`@grid`), -1 for a picture shader
    case 8: return s->g.turn_cost.empty() ? 0 : 1;                 // 1: loops with an exit are counted while they run (the turn budget)
    case 9: return s->for_endless ? (s->g.far ? 2 : 1) : 0;                         // 1: the text for an endless world (its walk pass is ec_see_glsl_endless, its calls have ec_shade_vend)
    default: return 0;
    }
}
// vox_see of shader k: 0 not used, 1 used with a reach that is no global, else 2 + the number of the uniform that holds it (list A owns ec_shader_info 5 to 8)
EC_API int ec_shader_see_info(int k) {
    const ShaderEntry* s = shader_at(k);
    if (!s || !s->g.uses_see) return 0;
    for (size_t i = 0; i < s->g.uniforms.size(); ++i) if (s->g.uniforms[i].key == s->g.see_reach) return 2 + int(i);
    return 1;
}
EC_API void ec_shader_see(int on) { g_shader_see_gpu = on != 0; }   // before a cart loads: 0 when the host cannot draw the walk pass (the shader then walks itself)
EC_API void ec_vox_aim(int on) { g_aim_on = on != 0; }              // the aim table of vox_see: 1 on, 0 off (the default)
// The console's own passes carry the whole prelude of the block world: a driver gets the functions their `main` reaches (shader_text.hpp).
EC_API const char* ec_see_glsl(void) { static const std::string t = glsl_reached(see_glsl()); return t.c_str(); }
EC_API const char* ec_see_glsl_boxes(int kind) {
    static const std::string t[3] = {glsl_reached(see_boxes_glsl()), glsl_reached(see_boxes_glsl_endless(false)), glsl_reached(see_boxes_glsl_endless(true))};
    return kind < 0 || kind > 2 ? "" : t[kind].c_str();
}
EC_API const char* ec_see_glsl_endless(void) { static const std::string t = glsl_reached(see_glsl_endless()); return t.c_str(); }
EC_API const char* ec_see_glsl_far(void) { static const std::string t = glsl_reached(see_glsl_far()); return t.c_str(); }
EC_API const char* ec_aim_glsl(int kind) { static const std::string t[3] = {glsl_reached(aim_glsl(0)), glsl_reached(aim_glsl(1)), glsl_reached(aim_glsl(2))}; return t[kind < 0 || kind > 2 ? 0 : kind].c_str(); }
EC_API const char* ec_see_glsl_clear(int kind) {
    static const std::string t[3] = {glsl_reached(see_clear_glsl(0)), glsl_reached(see_clear_glsl(1)), glsl_reached(see_clear_glsl(2))};
    return t[kind < 0 || kind > 2 ? 0 : kind].c_str();
}
EC_API const char* ec_see_glsl_aimed(int kind) { static const std::string t[3] = {glsl_reached(see_glsl_aimed(0)), glsl_reached(see_glsl_aimed(1)), glsl_reached(see_glsl_aimed(2))}; return t[kind < 0 || kind > 2 ? 0 : kind].c_str(); }
EC_API const char* ec_shader_uniform_name(int k, int u) {
    const ShaderEntry* s = shader_at(k);
    return (s && u >= 0 && size_t(u) < s->g.uniforms.size()) ? s->g.uniforms[size_t(u)].glsl_name.c_str() : "";
}
EC_API int ec_shader_uniform_kind(int k, int u) {
    const ShaderEntry* s = shader_at(k);
    return (s && u >= 0 && size_t(u) < s->g.uniforms.size()) ? s->g.uniforms[size_t(u)].kind : 0;
}
// The u8 arrays shader k reads with `name[i]` (each is a texture on a GPU host): its sampler's name, its length, an id that is the same
// in every shader that reads that array, and its bytes (the live globals: what the cart holds now, not at the `shade` call).
EC_API int ec_shader_array_count(int k) { const ShaderEntry* s = shader_at(k); return s ? int(s->g.arrays.size()) : 0; }
EC_API const char* ec_shader_array_name(int k, int a) {
    const ShaderEntry* s = shader_at(k);
    return (s && a >= 0 && size_t(a) < s->g.arrays.size()) ? s->g.arrays[size_t(a)].glsl_name.c_str() : "";
}
EC_API int ec_shader_array_len(int k, int a) {
    const ShaderEntry* s = shader_at(k);
    return (s && a >= 0 && size_t(a) < s->g.arrays.size()) ? int(s->g.arrays[size_t(a)].len) : 0;
}
EC_API int ec_shader_array_id(int k, int a) {
    const ShaderEntry* s = shader_at(k);
    return (s && a >= 0 && size_t(a) < s->g.arrays.size()) ? int(s->g.arrays[size_t(a)].off) : -1;
}
EC_API const uint8_t* ec_shader_array_data(int k, int a) {
    const ShaderEntry* s = shader_at(k);
    if (s && a >= 0 && size_t(a) < s->g.arrays.size() && s->g.arrays[size_t(a)].off == kSpriteSheetOff) return device_sprite_sheet();
    return (s && g_globals && a >= 0 && size_t(a) < s->g.arrays.size()) ? g_globals + s->g.arrays[size_t(a)].off : nullptr;
}
// What the work limit of one picture did since the last call of this function (plan 10.1): bit 0 a call drawn in 2 x 2, bit 1 a call left out. Clears.
EC_API int ec_shade_limits(void) {
    const int v = (g_picture_coarse ? 1 : 0) | (g_picture_cut ? 2 : 0);
    g_picture_coarse = g_picture_cut = false;
    return v;
}
EC_API int ec_shade_count(void) { return int(g_calls.size()); }
// before() (plan_GPU_SHADERS 10.11). 1 when some shader of the cart reads the picture of the tick before: a host that draws then has to draw (and keep) the
// picture after every tick, and call ec_shade_epoch to know when to forget it. The epoch goes up when the picture before is forgotten (a load, a hot swap, a reset).
EC_API int ec_shade_each_tick(void) { return (g_any_last || g_any_grid) ? 1 : 0; }
EC_API int ec_shade_epoch(void) { return g_last_epoch; }
EC_API int ec_shade_reads_before(void) { return g_any_last ? 1 : 0; }   // 1 when a shader of the cart reads before(): only then a host keeps the picture before (ec_shade_each_tick is also 1 for a cart with grids)
EC_API int ec_shade_has_last(void) { return g_last_ticks > 0 ? 1 : 0; }   // a tick has ended since the picture before was forgotten: what the cart shows is "the picture before", even with no shade call in it
EC_API void ec_shade_forget(void) { shade_forget_last(); }   // the host lost its graphics context: the picture before and the grids are empty on both sides
// Shader-filled grids (plan_GPU_SHADERS 10.12). A host that draws: after each tick, the fills of that tick (ec_shade_fill_count; per-call functions take
// 1048576 + i for fill i: ec_shade_info 0 the shader, 7 the tick, 13 the uniform count, ec_shade_uniforms) are drawn in order before the picture's calls, each over
// the whole grid into a second texture, which then becomes the grid; then ec_shade_fills_done. All grids are zero after an epoch change.
EC_API int ec_shade_grid_count(void) { return int(g_grids.size()); }
EC_API int ec_shade_grid_info(int k, int which) {   // 0 width, 1 height, 2 the cell is an f32, 3 the grid's shader
    if (!g_set || k < 0 || size_t(k) >= g_grids.size()) return 0;
    const GridBuf& gb = g_grids[size_t(k)];
    if (which == 0) return gb.w;
    if (which == 1) return gb.h;
    for (size_t i = 0; i < g_set->list.size(); ++i)
        if (g_set->list[i].grid == k) return which == 2 ? (g_set->list[i].gfloat ? 1 : 0) : int(i);
    return 0;
}
EC_API const uint32_t* ec_shade_grid_cells(int k) { return (k >= 0 && size_t(k) < g_grids.size() && !g_grids[size_t(k)].cur.empty()) ? g_grids[size_t(k)].cur.data() : nullptr; }   // the processor's copy (tests)
EC_API int ec_shade_fill_count(void) { return int(g_fills.size()); }
EC_API void ec_shade_fills_done(void) { g_fills.clear(); }
// 0 shader, 1..4 the rectangle x0 y0 x1 y1 on the screen, 5 6 camera, 7 tick number, 8 draw light (255 ambient), 9 light plane on,
// 10 the call has a picture snapshot, 11 12 the `pal` table (8 entries of 4 bits each), 13 uniform count
EC_API int ec_shade_info(int i, int which) {
    const ShadeCall* c = call_at(i);
    if (!c) return 0;
    switch (which) {
    case 0: return c->shader;
    case 1: return c->x0;
    case 2: return c->y0;
    case 3: return c->x1;
    case 4: return c->y1;
    case 5: return c->cam_x;
    case 6: return c->cam_y;
    case 7: return int(c->frame & 0x7fffffff);
    case 8: return c->dl;
    case 9: return c->plane ? 1 : 0;
    case 10: return c->snap_fb.empty() ? 0 : 1;
    case 11: case 12: {
        uint32_t v = 0;
        for (int e = 0; e < 8; ++e) v |= uint32_t(c->pal[(which - 11) * 8 + e] & 15) << (4 * e);
        return int(v);
    }
    case 13: return int(c->u32.size());
    case 14: return c->pw;   // the drawn pixel's size: the shader's own, or 2 x 2 when the picture was too heavy
    case 15: return c->ph;
    case 16: return c->serial;   // never used twice in a run; a host keeps what a before() call drew by it (plan 10.11)
    case 17: return c->has_vcam ? c->sun.buf : -1;   // the sun map's buffer the call keeps (-1 none: vox_sunlit answers 1)
    default: return 0;
    }
}
EC_API const uint32_t* ec_shade_uniforms(int i) { const ShadeCall* c = call_at(i); return c ? c->u32.data() : nullptr; }
EC_API const uint8_t* ec_shade_snap_fb(int i) { const ShadeCall* c = call_at(i); return c && !c->snap_fb.empty() ? c->snap_fb.data() : nullptr; }
EC_API const uint8_t* ec_away_hu() { return device().away_used ? device().hu : nullptr; }
EC_API const uint16_t* ec_away_dist() { return device().away_used ? device().dz : nullptr; }
EC_API const float* ec_shade_aim(int i) { const ShadeCall* c = call_at(i); return c && c->has_vcam ? c->aim : nullptr; }
EC_API const float* ec_shade_vcam(int i) { const ShadeCall* c = call_at(i); return c && c->has_vcam ? c->vcam : nullptr; }
// the ints of a call in an endless world (console_vox_gpu.hpp end_frame: home modulo 256, home, the ready count, the eye's block), null when the call's world was bounded
EC_API const int* ec_shade_vend(int i) { const ShadeCall* c = call_at(i); return c && c->has_vcam && c->endless ? c->vend : nullptr; }
// the sun map as the call kept it (console_vox_sun.hpp SunView): 0 on, 1 axis, 2 step, 3 offset, 4 sideways step a row, 5 climb a row, 6 rows, 7 8 the call's home minus the home the map was swept from; null when the call does not read `vox`
EC_API const float* ec_shade_sun(int i) { const ShadeCall* c = call_at(i); return c && c->has_vcam ? c->sun.p : nullptr; }
// the sun map's buffers (three; ec_shade_info(i, 17) says which one a call reads): 256 rows of 512 R32UI texels. Rows the host does not have yet: which 0 the first, 1 how many; ec_sun_sent after the upload
EC_API int ec_sun_rows(int buf, int which) { return vox::sun_rows(buf, which); }
EC_API const uint32_t* ec_sun_data(int buf) { return vox::sun_data(buf); }
EC_API void ec_sun_sent(int buf) { vox::sun_sent(buf); }
EC_API void ec_sun_resend(void) { vox::sun_resend(); }   // the host lost its textures: every row of every buffer is owed again
EC_API double ec_sun_ms(void) { return ember::console::vox::sun_ms(false); }
EC_API const uint8_t* ec_shade_snap_lp(int i) { const ShadeCall* c = call_at(i); return c && !c->snap_lp.empty() ? c->snap_lp.data() : nullptr; }
