#include "parser.hpp"
#include "typed_containers.hpp"
#include <cassert>
#include <sstream>
#include <set>
#include <map>
#include <unordered_map>
#include "safety.hpp"
#include "ast_cast.hpp"

namespace ember {

namespace {

struct P {
    std::vector<Token> toks;
    size_t i = 0;
    Program prog;
    std::vector<std::string> errs;
    std::vector<ParseErrorEntry> err_entries;  // same errors as `errs`, individually positioned
    // GA-LANG-03: namespaced types. ns_types_ holds every "M::Name" struct or
    // enum declared directly inside a `namespace M { }` anywhere in the token
    // stream (pre-scanned, so forward references and reopened namespaces work);
    // ns_enums_ is the enum subset. Shared with f-string sub-parsers.
    std::shared_ptr<std::set<std::string>> ns_types_ = std::make_shared<std::set<std::string>>();
    std::shared_ptr<std::set<std::string>> ns_enums_ = std::make_shared<std::set<std::string>>();
    // GA-LANG-14: bounded-list types `T[..N]` register a synthesized struct decl by name
    // (shared with f-string sub-parsers); flushed into prog.structs at the end of the parse.
    std::shared_ptr<std::vector<StructDecl>> tc_structs_ = std::make_shared<std::vector<StructDecl>>();
    std::shared_ptr<std::set<std::string>> tc_names_ = std::make_shared<std::set<std::string>>();
    std::string cur_ns_;   // lexical namespace while parsing a namespace body ("" = top-level)
    // GA-LANG-14: named-const sizes. Every integer-looking `const` global parsed so far
    // (declaration order = text order, so a forward reference is not found). The Expr node
    // is owned by the GlobalDecl's unique_ptr, so its address is stable. Shared with f-string sub-parsers.
    struct ConstSize { const Expr* init; std::string ns; bool is_int; Prim prim; };
    std::shared_ptr<std::map<std::string, ConstSize>> const_sizes_ =
        std::make_shared<std::map<std::string, ConstSize>>();
    // A size name that fell back to an OUTER const while its own namespace declares the same name
    // (necessarily later): checked once the whole file is parsed (TYPE_SYSTEM 16.9: forward reference).
    struct ShadowRef { std::string key, name; uint32_t line, col; };
    std::shared_ptr<std::vector<ShadowRef>> shadow_refs_ = std::make_shared<std::vector<ShadowRef>>();
    // Lexical local/parameter names in scope while parsing function/block/lambda bodies, so
    // `parse_size` can warn when a bare size identifier silently resolves to a global/namespace
    // `const` despite a shadowing local or parameter.
    std::vector<std::set<std::string>> local_scopes_;
    struct ScopeGuard {
        std::vector<std::set<std::string>>& scopes;
        explicit ScopeGuard(std::vector<std::set<std::string>>& s) : scopes(s) { scopes.emplace_back(); }
        ~ScopeGuard() { scopes.pop_back(); }
    };
    bool is_local_in_scope(const std::string& name) const {
        for (const auto& sc : local_scopes_)
            if (sc.count(name)) return true;
        return false;
    }
    void record_local(const std::string& name) {
        if (!local_scopes_.empty() && !name.empty() && name != "_")
            local_scopes_.back().insert(name);
    }
    // GA-LANG-14 phase 2: a growable list global starts empty. `= []` is the same as nothing; anything
    // else, and `const`, is refused here with what to write instead.
    void fix_list_global(GlobalDecl& g, bool is_const) {
        if (!tc::is_growable(g.ty.get())) return;
        if (is_const)
            throw ParseError(std::string("a const ") + (tc::is_map(g.ty.get()) ? "map" : "list") + " would stay empty for ever: write `global " + g.name + ": " + g.ty->to_string() +
                             ";` and fill it in your @entry function", peek().line, peek().col);
        if (!g.init) return;
        auto* al = ast_as<ArrayLit*>(g.init.get());
        if (tc::is_map(g.ty.get()))
            throw ParseError("a map starts empty: fill it in your @entry function (`" + g.name + "[k] = v;`)",
                             g.init->loc.line, g.init->loc.col);
        if (al && al->elements.empty() && !al->repeat) { g.init.reset(); return; }
        throw ParseError("a growable list starts empty: fill it in your @entry function (`push(" + g.name + ", v);`)",
                         g.init->loc.line, g.init->loc.col);
    }
    void record_const(const GlobalDecl& g, bool is_const) {
        if (!is_const || !g.init) return;
        bool ii = g.ty && g.ty->struct_name.empty() && !g.ty->is_slice && g.ty->array_len == 0 &&
                  !g.ty->elem && !g.ty->is_gc_ref && !g.ty->is_fn_handle && !g.ty->is_lambda && g.ty->enum_name.empty() && g.ty->prim >= Prim::I8 && g.ty->prim <= Prim::U64;
        (*const_sizes_)[g.key()] = ConstSize{g.init.get(), g.ns, ii, g.ty ? g.ty->prim : Prim::Void};
    }
    // Lookup `name` as written inside namespace `ns`: qualified as written, else ns::name then name.
    const ConstSize* find_const(const std::string& name, const std::string& ns) const {
        if (name.find("::") == std::string::npos && !ns.empty()) {
            auto it = const_sizes_->find(ns + "::" + name);
            if (it != const_sizes_->end()) return &it->second;
        }
        auto it = const_sizes_->find(name);
        return it == const_sizes_->end() ? nullptr : &it->second;
    }
    // Does `v` (an exact int64 value; u64 is held as its bit pattern, so only 0..INT64_MAX counts)
    // fit the integer type `p`? Prim::Void is an untyped literal: any int64.
    static bool fits(Prim p, int64_t v) {
        switch (p) {
            case Prim::I8: return v >= INT8_MIN && v <= INT8_MAX;
            case Prim::I16: return v >= INT16_MIN && v <= INT16_MAX;
            case Prim::I32: return v >= INT32_MIN && v <= INT32_MAX;
            case Prim::U8: return v >= 0 && v <= UINT8_MAX;
            case Prim::U16: return v >= 0 && v <= UINT16_MAX;
            case Prim::U32: return v >= 0 && v <= int64_t(UINT32_MAX);
            case Prim::U64: return v >= 0;
            default: return true;
        }
    }
    static bool wrap_to(Prim p, int64_t v, int64_t& out) {
        switch (p) {
            case Prim::I8: out = int8_t(v); return true;   case Prim::I16: out = int16_t(v); return true;
            case Prim::I32: out = int32_t(v); return true; case Prim::I64: out = v; return true;
            case Prim::U8: out = uint8_t(v); return true;  case Prim::U16: out = uint16_t(v); return true;
            case Prim::U32: out = uint32_t(v); return true; case Prim::U64: out = v; return true;
            default: return false;
        }
    }
    static int prim_bits(Prim p) {
        switch (p) {
            case Prim::I8: case Prim::U8: return 8;   case Prim::I16: case Prim::U16: return 16;
            case Prim::I32: case Prim::U32: return 32; default: return 64;
        }
    }
    // A size name's value is the const's run-time value: the initializer is evaluated in the const's own
    // declared integer type (typed operands, cast widths), and ANY intermediate or final value that does
    // not fit its type makes the const "not an integer const" instead of silently wrapping or widening.
    bool eval_named(const ConstSize& c, int depth, int64_t& out) const {
        Prim t = Prim::Void;
        return c.is_int && eval_const(c.init, c.ns, depth + 1, out, t) && fits(c.prim, out);
    }
    // `ty` is the expression's integer type; Prim::Void marks an untyped literal that adopts the other operand's.
    bool eval_const(const Expr* e, const std::string& ns, int depth, int64_t& out, Prim& ty) const {
        if (!e || depth > 64) return false;
        if (auto il = ast_as<const IntLit*>(e)) { out = il->v; ty = Prim::Void; return true; }
        auto ref = [&](const std::string& nm) {
            const ConstSize* c = find_const(nm, ns);
            if (!c || !eval_named(*c, depth, out)) return false;
            ty = c->prim; return true;
        };
        if (auto id = ast_as<const Ident*>(e)) return ref(id->name);
        if (auto ea = ast_as<const EnumAccessExpr*>(e)) return ref(ea->enum_name + "::" + ea->variant);
        if (auto u = ast_as<const UnaryExpr*>(e)) {
            int64_t v;
            if (u->op != UnaryExpr::Op::Neg || !eval_const(u->operand.get(), ns, depth + 1, v, ty)) return false;
            return !__builtin_sub_overflow(int64_t(0), v, &out) && fits(ty, out);
        }
        if (auto c = ast_as<const CastExpr*>(e)) {
            int64_t v; Prim vt;
            if (!c->to || !c->to->struct_name.empty() || c->to->is_slice || c->to->array_len || c->to->elem) return false;
            if (!eval_const(c->operand.get(), ns, depth + 1, v, vt) || !wrap_to(c->to->prim, v, out)) return false;
            ty = c->to->prim; return true;
        }
        if (auto b = ast_as<const BinExpr*>(e)) {
            int64_t l, r; Prim lt, rt;
            if (!eval_const(b->lhs.get(), ns, depth + 1, l, lt) || !eval_const(b->rhs.get(), ns, depth + 1, r, rt)) return false;
            if (lt != Prim::Void && rt != Prim::Void && lt != rt) return false;   // mixed types: not folded
            ty = lt != Prim::Void ? lt : rt;
            // an untyped literal must itself be representable in the other operand's type
            if (!fits(ty, l) || !fits(ty, r)) return false;
            using O = BinExpr::Op;
            bool ok;
            switch (b->op) {
                case O::Add: ok = !__builtin_add_overflow(l, r, &out); break;
                case O::Sub: ok = !__builtin_sub_overflow(l, r, &out); break;
                case O::Mul: ok = !__builtin_mul_overflow(l, r, &out); break;
                case O::Div: ok = !(r == 0 || (l == INT64_MIN && r == -1)); if (ok) out = l / r; break;
                case O::Mod: ok = !(r == 0 || (l == INT64_MIN && r == -1)); if (ok) out = l % r; break;
                case O::Shl: ok = r >= 0 && r <= 62 && r < prim_bits(ty == Prim::Void ? Prim::I64 : ty);
                             if (ok) out = int64_t(uint64_t(l) << r); break;
                case O::Shr: ok = r >= 0 && r < prim_bits(ty == Prim::Void ? Prim::I64 : ty); if (ok) out = l >> r; break;
                case O::And: out = l & r; ok = true; break;
                case O::Or:  out = l | r; ok = true; break;
                default: return false;
            }
            return ok && fits(ty, out);
        }
        return false;
    }
    // `Ident (:: Ident)*` starting at token k (not consumed).
    std::string qualified_at(size_t k) const {
        if (at(k).kind != Tk::Ident) return "";
        std::string n = at(k).text;
        while (at(k+1).kind == Tk::DoubleColon && at(k+2).kind == Tk::Ident) { n += "::" + at(k+2).text; k += 2; }
        return n;
    }
    bool names_int_const_at(size_t k) const {
        std::string q = qualified_at(k);
        if (q.empty()) return false;
        const ConstSize* c = find_const(q, cur_ns_);
        return c && c->is_int;
    }
    // Array size / list capacity / repeat count: an integer literal or the name of an integer
    // const declared earlier. `what` names the position for the non-size fallback error.
    uint32_t parse_size(const char* what) {
        if (at(Tk::Ident)) {
            const Token nt = peek();
            std::string q = read_qualified_name();
            int64_t v = 0;
            const ConstSize* c = find_const(q, cur_ns_);
            if (c && q.find("::") == std::string::npos && !cur_ns_.empty() && c->ns != cur_ns_)
                shadow_refs_->push_back({cur_ns_ + "::" + q, q, nt.line, nt.col});
            if (!c || !eval_named(*c, 0, v))
                throw ParseError("array size '" + q + "' must name an integer const declared earlier in the "
                                 "file whose value fits its declared type (e.g. `const " + q + ": i64 = 64;`)",
                                 nt.line, nt.col);
            if (v <= 0)
                throw ParseError("array size '" + q + "' is zero or negative (got " + std::to_string(v) + ")",
                                 nt.line, nt.col);
            if (uint64_t(v) > 0xFFFFFFFFull)
                throw ParseError("array size " + std::to_string(v) + " overflows the uint32 element count (max " +
                                 std::to_string(uint64_t(0xFFFFFFFFu)) + ")", nt.line, nt.col);
            if (q.find("::") == std::string::npos && is_local_in_scope(q)) {
                const std::string const_key = c->ns.empty() ? q : (c->ns + "::" + q);
                prog.size_shadow_refs.push_back({q, const_key, uint32_t(v), loc(nt)});
            }
            return uint32_t(v);
        }
        const Token& n = expect(Tk::IntLit, what);
        // Validate the array size before the uint32_t truncation (a wrapped size would silently
        // become a tiny array). n.ivalue is a bit-cast u64 for literals above i64::MAX.
        uint64_t sz_raw = uint64_t(n.ivalue);
        if (n.ivalue <= 0)
            throw ParseError("array size must be a positive integer (got " + std::to_string(n.ivalue) + ")",
                             n.line, n.col);
        if (sz_raw > uint64_t(0xFFFFFFFFu))
            throw ParseError("array size " + std::to_string(sz_raw) + " overflows the uint32 element count (max " +
                             std::to_string(uint64_t(0xFFFFFFFFu)) + ")", n.line, n.col);
        return uint32_t(n.ivalue);
    }
    int lambda_counter = 0;  // #20: unique suffix for synthetic __lambda_N fns
    int expr_depth = 0;  // recursion depth guard (DoS prevention — audit HIGH finding)
    static constexpr int MAX_EXPR_DEPTH = 512;  // generous for legit code, small enough to prevent stack overflow
    // Security audit F112: every `[]`/`[N]` suffix wraps the type in one more
    // shared_ptr<Type> link; an unbounded `u8[][][]...` chain made ~Type and
    // every recursive Type helper (same/to_string/byte_size, frame width)
    // overflow the stack. Total type nesting (suffixes + nested fn(...)
    // signatures) is capped here, in the one place every type is built.
    int type_depth = 0;
    static constexpr int MAX_TYPE_DEPTH = 32;
    // Security audit F113: f-string interpolations are re-lexed into a fresh
    // sub-parser; its depth counters started at 0, so nesting never counted
    // toward MAX_EXPR_DEPTH and each live level kept full copies of the
    // remaining body (~10,000x parse-time memory amplification, and a JS
    // stack overflow on WASM). Nesting is capped and the sub-parser inherits
    // the parent's depth.
    int fstring_depth = 0;
    static constexpr int MAX_FSTRING_DEPTH = 8;
    // else-if chains are parsed iteratively. Sema and thin_lower walk them
    // iteratively too; the x86 tree-walker (codegen.cpp) still recurses per
    // arm, so the arm count stays capped for it.
    static constexpr size_t MAX_ELSE_IF_ARMS = 1024;
    struct DepthGuard {
        int& d; const int max; const Token& tok;
        DepthGuard(int& d_, int max_, const Token& t) : d(d_), max(max_), tok(t) { if (++d > safety::platform_depth_cap(max) || safety::stack_exhausted()) { --d; throw ParseError("recursion depth exceeded (nesting too deep)", t.line, t.col); } }
        ~DepthGuard() { --d; }
    };

    const Token& peek() const { return toks[i]; }
    const Token& peek(int off) const { return toks[std::min(size_t(i + off), toks.size() - 1)]; }
    const Token& at(size_t k) const { return toks[std::min(k, toks.size()-1)]; }
    const Token& adv() { return toks[i < toks.size()-1 ? i++ : i]; }
    bool at(Tk k) const { return toks[i].kind == k; }
    bool accept(Tk k) { if (at(k)) { adv(); return true; } return false; }
    // End position (line/col right after the last character) of a token,
    // walking its text so multi-line tokens (e.g. strings with embedded
    // newlines) land on the line they actually end on.
    static void end_of(const Token& t, uint32_t& line, uint32_t& col) {
        line = t.line; col = t.col;
        for (char c : t.text) { if (c == '\n') { ++line; col = 1; } else ++col; }
    }

    const Token& expect(Tk k, const char* what) {
        if (!at(k)) {
            if (at(Tk::DotDot) && k != Tk::DotDot)   // `let r = 0..5;`: a range is not a value
                throw ParseError("a range (`a..b`) is not a value of its own: write it in `for (i in a..b)`, as a slice "
                                 "`arr[a..b]`, or as `a..=b` in a match or case pattern", peek().line, peek().col);
            // Anchor the error right after the last successfully-consumed
            // token, not at whatever unrelated token the parser next
            // stumbles on - a missing ';' can otherwise get reported many
            // lines away, at the next token that finally fails to fit.
            if (i > 0) {
                uint32_t line, col;
                end_of(toks[i-1], line, col);
                throw ParseError(std::string("expected ")+what, line, col);
            }
            throw ParseError(std::string("expected ")+what, peek().line, peek().col);
        }
        return adv();
    }

    void prescan_namespaces() {
        size_t k = 0;
        while (k < toks.size()) {
            if (toks[k].kind == Tk::Kw_namespace && at(k+1).kind == Tk::Ident && at(k+2).kind == Tk::LBrace) {
                std::string ns = toks[k+1].text;
                size_t depth = 1; k += 3;
                while (k < toks.size() && toks[k].kind != Tk::Eof && depth > 0) {
                    Tk kd = toks[k].kind;
                    if (kd == Tk::LBrace) ++depth;
                    else if (kd == Tk::RBrace) --depth;
                    else if (depth == 1 && (kd == Tk::Kw_struct || kd == Tk::Kw_enum) && at(k+1).kind == Tk::Ident) {
                        ns_types_->insert(ns + "::" + toks[k+1].text);
                        if (kd == Tk::Kw_enum) ns_enums_->insert(ns + "::" + toks[k+1].text);
                    }
                    ++k;
                }
            } else ++k;
        }
    }
    // Inside `namespace M`, a bare name that M declares as a struct/enum
    // resolves to M::name (inner scope first, then global).
    std::string qualify_type(const std::string& n, bool enum_only = false) const {
        if (cur_ns_.empty() || n.find("::") != std::string::npos) return n;
        std::string q = cur_ns_ + "::" + n;
        const auto& set = enum_only ? *ns_enums_ : *ns_types_;
        return set.count(q) ? q : n;
    }
    // Ident (:: Ident)* starting at the current token (an Ident). Joined with "::".
    std::string read_qualified_name() {
        std::string n = adv().text;
        while (at(Tk::DoubleColon) && peek(1).kind == Tk::Ident) {
            adv(); n += "::" + adv().text;
        }
        return n;
    }
    // Lookahead: Ident (:: Ident)+ '{' at the current token.
    bool at_qualified_brace() const {
        size_t k = i;
        if (at(k).kind != Tk::Ident) return false;
        size_t segs = 1;
        while (at(k+1).kind == Tk::DoubleColon && at(k+2).kind == Tk::Ident) { k += 2; ++segs; }
        return segs > 1 && at(k+1).kind == Tk::LBrace;
    }

    Loc loc(const Token& t) { return {t.line, t.col}; }

    // --- types ---
    std::shared_ptr<Type> parse_type() {
        DepthGuard dg(expr_depth, MAX_EXPR_DEPTH, peek());
        // F112: a nested fn(...) signature type counts one level; each array/
        // slice suffix below counts one more.
        struct TypeDepthScope {
            int& d; int added = 0;
            explicit TypeDepthScope(int& x) : d(x) {}
            ~TypeDepthScope() { d -= added; }
            void bump(const Token& at) {
                ++d; ++added;
                if (d > MAX_TYPE_DEPTH)
                    throw ParseError("type nested too deeply (more than " +
                                     std::to_string(MAX_TYPE_DEPTH) +
                                     " array/slice/fn levels)", at.line, at.col);
            }
        } tds(type_depth);
        tds.bump(peek());
        std::shared_ptr<Type> t = std::make_shared<Type>();
        const Token& tk = peek();
        auto prim = [&](Prim p){ t->prim = p; adv(); };
        switch (tk.kind) {
        case Tk::Kw_void: prim(Prim::Void); break;
        case Tk::Kw_bool: prim(Prim::Bool); break;
        case Tk::Kw_i8: prim(Prim::I8); break;  case Tk::Kw_i16: prim(Prim::I16); break;
        case Tk::Kw_i32: prim(Prim::I32); break; case Tk::Kw_i64: prim(Prim::I64); break;
        case Tk::Kw_u8: prim(Prim::U8); break;  case Tk::Kw_u16: prim(Prim::U16); break;
        case Tk::Kw_u32: prim(Prim::U32); break; case Tk::Kw_u64: prim(Prim::U64); break;
        case Tk::Kw_f32: prim(Prim::F32); break; case Tk::Kw_f64: prim(Prim::F64); break;
        case Tk::Kw_fn: {
            // v1.0 Tier 2 (docs/planning/plan_FUNCTION_REFS.md §2): a bare `fn` is the
            // function-handle type (i64 with is_fn_handle=true). A bare `fn`
            // accepts any fn (the call-target guard validates the handle at the
            // call site, §5) — the unsound backward-compat fallback.
            //
            // Parameterized `fn(Args) -> Ret` (closes the bare-fn signature
            // hole): a fn type WITH a recorded signature type-checks the args
            // at every call site through it (sema's indirect-call path checks
            // against recorded_params/recorded_ret when has_recorded_sig). Two
            // `fn(i64)->i64` types are equal; `fn(i64)->i64` != `fn(i64,i64)->i64`
            // (Type::same compares recorded sigs). A bare `fn` stays same-as a
            // specific fn (the one subtyping direction — a bare-`fn` param
            // accepts a specific &fn), so existing `let h: fn = &id` still works.
            //
            // Unambiguous: parse_type is only called in type positions (param/
            // ret/let annotations, as/sizeof operands), never where a `fn`
            // declaration could start (that path consumes Kw_fn at parse_top).
            t->prim = Prim::I64; t->is_fn_handle = true; adv();
            // optional `(Type, Type, ...) -> Type` signature after `fn`.
            // A bare `fn` (no following '(') stays the unsound fallback.
            if (at(Tk::LParen)) {
                adv();  // '('
                t->has_recorded_sig = true;
                if (!at(Tk::RParen)) {
                    do {
                        t->recorded_params.push_back(parse_type());
                    } while (accept(Tk::Comma));
                }
                expect(Tk::RParen, "')'");
                expect(Tk::Arrow, "'->' in function type");
                t->recorded_ret = parse_type();
            }
            break;
        }
        case Tk::Star: {
            // Tier 3 GC heap reference type `*T` (8-byte managed pointer to GcHeap object).
            tds.bump(tk);
            adv();
            auto inner = parse_type();
            t->prim = Prim::I64;
            t->is_gc_ref = true;
            t->elem = std::move(inner);
            break;
        }
        case Tk::DoubleColon: {
            // Root-qualified top-level type `::P` (bypasses namespace shadowing inside `namespace M`).
            adv();
            const Token& nt = expect(Tk::Ident, "type name after '::'");
            if (at(Tk::DoubleColon))
                throw ParseError("use '" + nt.text + "::...' without a leading '::' for namespace types",
                                 peek().line, peek().col);
            t->prim = Prim::Void;
            t->struct_name = nt.text;
            break;
        }
        case Tk::Ident:
            // Contextual `lambda fn(Args) -> Ret` type syntax (16-byte closure
            // {slot, env_ptr}). Distinct from `fn(Args) -> Ret` (8-byte fn handle).
            if (tk.text == "lambda" && peek(1).kind == Tk::Kw_fn) {
                adv(); // 'lambda'
                adv(); // 'fn'
                t->prim = Prim::I64;
                t->is_lambda = true;
                t->has_recorded_sig = true;
                expect(Tk::LParen, "'(' in lambda type");
                if (!at(Tk::RParen)) {
                    do {
                        t->recorded_params.push_back(parse_type());
                    } while (accept(Tk::Comma));
                }
                expect(Tk::RParen, "')'");
                if (accept(Tk::Arrow)) {
                    t->recorded_ret = parse_type();
                } else {
                    t->recorded_ret = std::make_shared<Type>(type_void());
                }
                break;
            }
            // named struct type (resolved in sema) — prim=Void is the neutral
            // "named type" marker. Sema resolves it: prim=Void stays for
            // by-value structs (in the StructLayoutTable), prim=I64 for opaque
            // handles (not in the table). This lets Type::same() distinguish
            // by-value structs from opaque handles with the same name.
            t->prim = Prim::Void;
            {
                Loc ql = loc(tk);
                std::string qn = read_qualified_name();
                if (qn == "map" && at(Tk::LBracket) &&
                    peek(1).kind != Tk::IntLit && !names_int_const_at(i + 1)) {
                    // GA-LANG-14 phase 3: map `map[K]V` = struct { s: Core[1] }, Core = struct { k: K[]; v: V[] }. Every suffix after V
                    // belongs to V (`map[u32]i64[4]` maps to arrays).
                    adv();   // '['
                    auto kty = parse_type();
                    expect(Tk::RBracket, "']' after the key type of a map");
                    auto vty = parse_type();
                    const std::string name = "map[" + kty->to_string() + "]" + vty->to_string();
                    // A value `string` is a text the map keeps a copy of: `map$text { a, e }` (start and end in the letters, the core's `b`).
                    const bool text_val = !vty->is_slice && vty->array_len == 0 && vty->struct_name == "string" && vty->prim == Prim::Void;
                    const std::string core = name + "$c";
                    *t = Type{};
                    t->prim = Prim::Void;
                    t->struct_name = name;
                    if (tc_names_->insert(name).second) {
                        StructDecl cd; cd.name = core; cd.synthesized = true; cd.loc = ql;
                        // A map with words as keys (`map[string]V`) keeps its own copy of the letters: the key entries are
                        // `map$key { a, e, h }` (start and end in the letters, the 64-bit hash) and the core has a third slice `b`.
                        const bool text_key = !kty->is_slice && kty->array_len == 0 && kty->struct_name == "string" && kty->prim == Prim::Void;
                        if (text_key && tc_names_->insert("map$key").second) {
                            StructDecl kd; kd.name = "map$key"; kd.synthesized = true; kd.loc = ql;
                            auto fld = [&](const char* n, Prim p) {
                                FieldDecl f; f.name = n; f.ty = std::make_shared<Type>(make_prim(p)); kd.fields.push_back(std::move(f));
                            };
                            fld("a", Prim::U32); fld("e", Prim::U32); fld("h", Prim::U64);
                            tc_structs_->push_back(std::move(kd));
                        }
                        if (text_val && tc_names_->insert("map$text").second) {
                            StructDecl vd; vd.name = "map$text"; vd.synthesized = true; vd.loc = ql;
                            for (const char* n : {"a", "e"}) {
                                FieldDecl f; f.name = n; f.ty = std::make_shared<Type>(make_prim(Prim::U32)); vd.fields.push_back(std::move(f));
                            }
                            tc_structs_->push_back(std::move(vd));
                        }
                        std::shared_ptr<Type> kelem = kty;
                        if (text_key) { kelem = std::make_shared<Type>(); kelem->prim = Prim::Void; kelem->struct_name = "map$key"; }
                        FieldDecl kf; kf.name = "k"; kf.ty = std::make_shared<Type>(make_slice(kelem));
                        if (text_val) { vty = std::make_shared<Type>(); vty->prim = Prim::Void; vty->struct_name = "map$text"; }
                        FieldDecl vf; vf.name = "v"; vf.ty = std::make_shared<Type>(make_slice(vty));
                        cd.fields.push_back(std::move(kf));
                        cd.fields.push_back(std::move(vf));
                        if (text_key || text_val) {
                            FieldDecl bf; bf.name = "b"; bf.ty = std::make_shared<Type>(make_slice(std::make_shared<Type>(make_prim(Prim::U8))));
                            cd.fields.push_back(std::move(bf));
                        }
                        StructDecl sd; sd.name = name; sd.synthesized = true; sd.loc = ql;
                        FieldDecl sf; sf.name = "s"; sf.ty = std::make_shared<Type>();
                        sf.ty->array_len = 1;
                        sf.ty->elem = std::make_shared<Type>();
                        sf.ty->elem->prim = Prim::Void; sf.ty->elem->struct_name = core;
                        sd.fields.push_back(std::move(sf));
                        tc_structs_->push_back(std::move(cd));
                        tc_structs_->push_back(std::move(sd));
                    }
                    break;
                }
                if (qn.find("::") != std::string::npos)
                    prog.qualified_type_refs.push_back({qn, ql});
                else
                    qn = qualify_type(qn);
                t->struct_name = qn;
            }
            break;
        default:
            throw ParseError("expected type", tk.line, tk.col);
        }
        // postfix array/slice suffixes
        while (at(Tk::LBracket)) {
            tds.bump(peek());   // F112: bounded suffix chain
            const Token lb = peek();
            adv(); // '['
            if (accept(Tk::RBracket)) {
                auto e = std::make_shared<Type>(*t);
                *t = Type{};
                t->is_slice = true; t->elem = e;
            } else if (at(Tk::DotDot)) {
                // GA-LANG-14: bounded list `T[..N]`.
                const Token dd = peek();
                adv();
                if (at(Tk::RBracket)) {
                    // GA-LANG-14 phase 2: growable list `T[..]` = struct { s: Core[1] }, Core = struct { v: T[] }.
                    adv();
                    auto e = std::make_shared<Type>(*t);
                    const std::string name = e->to_string() + "[..]";
                    const std::string core = name + "$c";
                    *t = Type{};
                    t->prim = Prim::Void;
                    t->struct_name = name;
                    if (tc_names_->insert(name).second) {
                        StructDecl cd; cd.name = core; cd.synthesized = true; cd.loc = loc(lb);
                        FieldDecl vf; vf.name = "v"; vf.ty = std::make_shared<Type>(make_slice(e));
                        cd.fields.push_back(std::move(vf));
                        StructDecl sd; sd.name = name; sd.synthesized = true; sd.loc = loc(lb);
                        FieldDecl sf; sf.name = "s"; sf.ty = std::make_shared<Type>();
                        sf.ty->array_len = 1;
                        sf.ty->elem = std::make_shared<Type>();
                        sf.ty->elem->prim = Prim::Void; sf.ty->elem->struct_name = core;
                        sd.fields.push_back(std::move(sf));
                        tc_structs_->push_back(std::move(cd));
                        tc_structs_->push_back(std::move(sd));
                    }
                    continue;
                }
                const uint32_t cap = parse_size("integer list capacity");
                expect(Tk::RBracket, "']'");
                auto e = std::make_shared<Type>(*t);
                const std::string name = e->to_string() + "[.." + std::to_string(cap) + "]";
                *t = Type{};
                t->prim = Prim::Void;
                t->struct_name = name;
                if (tc_names_->insert(name).second) {
                    StructDecl sd; sd.name = name; sd.synthesized = true; sd.loc = loc(lb);
                    FieldDecl lf; lf.name = "len"; lf.ty = std::make_shared<Type>(type_i64());
                    FieldDecl itf; itf.name = "items"; itf.ty = std::make_shared<Type>();
                    itf.ty->array_len = cap; itf.ty->elem = std::make_shared<Type>(*e);
                    sd.fields.push_back(std::move(lf)); sd.fields.push_back(std::move(itf));
                    tc_structs_->push_back(std::move(sd));
                }
            } else {
                const uint32_t sz = parse_size("integer array size");
                auto e = std::make_shared<Type>(*t);
                *t = Type{};
                t->array_len = sz;
                t->elem = e;
                expect(Tk::RBracket, "']'");
            }
        }
        return t;
    }

    // --- annotations ---
    Annotation parse_annotation() {
        Annotation a;
        { const Token& at = expect(Tk::At, "'@'"); a.line = at.line; a.col = at.col; }
        a.name = expect(Tk::Ident, "annotation name").text;
        if (accept(Tk::LParen)) {
            if (!at(Tk::RParen)) {
                do {
                    const Token& t = peek();
                    if (accept(Tk::Minus)) {
                        const Token& nt = peek();
                        if (nt.kind==Tk::IntLit || nt.kind==Tk::FloatLit) {
                            a.args.push_back("-" + nt.text); a.arg_is_ident.push_back(false); adv();
                        } else throw ParseError("expected numeric literal after '-' in annotation args", nt.line, nt.col);
                    } else if (t.kind==Tk::Ident && a.name=="layout") {
                        a.args.push_back(t.text); a.arg_is_ident.push_back(true); adv();
                    } else if (t.kind==Tk::IntLit || t.kind==Tk::FloatLit || t.kind==Tk::StringLit || t.kind==Tk::RawStringLit || t.kind==Tk::BoolLit) {
                        a.args.push_back(t.text); a.arg_is_ident.push_back(false); adv();
                    } else throw ParseError("an annotation takes the numbers or words themselves, not a name of a constant or a sum: write `@grid(160, 72)`", t.line, t.col);
                } while (accept(Tk::Comma));
            }
            expect(Tk::RParen, "')'");
        }
        return a;
    }

    // --- declarations ---
    // parses `NAME: TYPE [= LITERAL]` - a default value must be a bare
    // literal (int/float/bool/string), not an arbitrary expression (see
    // DefaultValue's doc comment in ast.hpp for why).
    Param parse_param() {
        Param p;
        p.loc = loc(peek());
        p.name = expect(Tk::Ident, "parameter name").text;
        expect(Tk::Colon, "':'");
        p.ty = parse_type();
        if (tc::is_growable(p.ty.get())) {
            // GA-LANG-14 phase 2: `l: T[..]` is a reference to the caller's list: the one-element slice of its core struct
            auto core = std::make_shared<Type>();
            core->prim = Prim::Void; core->struct_name = p.ty->struct_name + "$c";
            auto ref = std::make_shared<Type>(make_slice(core));
            ref->list_ref = true;
            p.ty = ref;
        }
        if (accept(Tk::Assign)) {
            const Token& lt = peek();
            switch (lt.kind) {
            case Tk::IntLit:    p.default_val.kind = DefaultValue::Kind::Int;    p.default_val.i = lt.ivalue; p.default_val.wide = lt.wide; adv(); break;
            case Tk::FloatLit:  p.default_val.kind = DefaultValue::Kind::Float;  p.default_val.f = lt.fvalue; p.default_val.f_is_f32 = lt.f32_suffix; adv(); break;
            case Tk::BoolLit:   p.default_val.kind = DefaultValue::Kind::Bool;   p.default_val.b = lt.bvalue; adv(); break;
            case Tk::StringLit:
            case Tk::RawStringLit: p.default_val.kind = DefaultValue::Kind::String; p.default_val.s = lt.text;   adv(); break;
            default:
                throw ParseError("default parameter value must be a literal (int/float/bool/string)", lt.line, lt.col);
            }
        }
        return p;
    }

    std::unique_ptr<FuncDecl> parse_func(std::vector<Annotation> anns) {
        auto f = std::make_unique<FuncDecl>();
        expect(Tk::Kw_fn, "'fn'");
        f->name = expect(Tk::Ident, "function name").text;
        f->annotations = std::move(anns);
        f->loc = loc(toks[i - 1]); // the name token just consumed; refined below
        ScopeGuard fn_scope(local_scopes_);
        expect(Tk::LParen, "'('");
        if (!at(Tk::RParen)) {
            do {
                Param p = parse_param();
                record_local(p.name);
                f->params.push_back(std::move(p));
            } while (accept(Tk::Comma));
        }
        expect(Tk::RParen, "')'");
        // trailing-defaults-only (once a defaulted param appears, every
        // subsequent one must be too) - checked here (structural shape),
        // not in sema, using each param's own loc for a precise error.
        {
            bool seen_default = false;
            for (auto& p : f->params) {
                if (p.default_val.kind != DefaultValue::Kind::None) seen_default = true;
                else if (seen_default) {
                    throw ParseError("parameter '" + p.name + "' without a default cannot follow "
                        "a parameter with a default value", p.loc.line, p.loc.col);
                }
            }
        }
        if (accept(Tk::Arrow)) {
            f->ret = parse_type();
        } else { f->ret = std::make_shared<Type>(type_void()); }
        f->loc = loc(peek());
        f->body = parse_block();
        return f;
    }

    std::unique_ptr<StructDecl> parse_struct(std::vector<Annotation> anns = {}) {
        auto s = std::make_unique<StructDecl>();
        expect(Tk::Kw_struct, "'struct'");
        s->name = expect(Tk::Ident, "struct name").text;
        s->annotations = std::move(anns);
        s->loc = loc(toks[i-1]);
        expect(Tk::LBrace, "'{'");
        while (!at(Tk::RBrace) && !at(Tk::Eof)) {
            FieldDecl fd;
            fd.loc = loc(peek());
            fd.name = expect(Tk::Ident, "field name").text;
            expect(Tk::Colon, "':'");
            fd.ty = parse_type();
            if (accept(Tk::Assign)) {   // GA-LANG-16: field default, a bare literal (a number may be negative)
                bool neg = false;
                if (at(Tk::Minus) && (peek(1).kind == Tk::IntLit || peek(1).kind == Tk::FloatLit)) { neg = true; adv(); }
                const Token& lt = peek();
                switch (lt.kind) {
                case Tk::IntLit:
                    fd.default_val.kind = DefaultValue::Kind::Int;
                    fd.default_val.i = neg ? int64_t(uint64_t(0) - uint64_t(lt.ivalue)) : lt.ivalue;
                    fd.default_val.wide = lt.wide && !(neg && lt.ivalue == INT64_MIN);
                    fd.default_val.neg = neg && fd.default_val.wide;
                    adv(); break;
                case Tk::FloatLit: fd.default_val.kind = DefaultValue::Kind::Float; fd.default_val.f = neg ? -lt.fvalue : lt.fvalue; fd.default_val.f_is_f32 = lt.f32_suffix; adv(); break;
                case Tk::BoolLit:  fd.default_val.kind = DefaultValue::Kind::Bool;  fd.default_val.b = lt.bvalue; adv(); break;
                case Tk::StringLit:
                case Tk::RawStringLit: fd.default_val.kind = DefaultValue::Kind::String; fd.default_val.s = lt.text; adv(); break;
                default:
                    throw ParseError("a field default must be a literal (a number, true/false or a string), like `x: i64 = 3;`", lt.line, lt.col);
                }
                if (at(Tk::Comma) || at(Tk::RBrace))
                    throw ParseError("a struct field ends with `;`, not `,`: write `" + fd.name + ": TYPE = value;`", peek().line, peek().col);
                if (!at(Tk::Semicolon))
                    throw ParseError("a field default must be a literal (a number, true/false or a string), like `x: i64 = 3;`", peek().line, peek().col);
            }
            s->fields.push_back(std::move(fd));
            expect(Tk::Semicolon, "';'");
        }
        expect(Tk::RBrace, "'}'");
        return s;
    }

    [[noreturn]] void throw_const_no_init(const std::string& name) {
        throw ParseError("const '" + name + "' needs an initializer (`const " + name + ": T = value;`)",
                         peek().line, peek().col);
    }

    std::unique_ptr<GlobalDecl> parse_global() {
        auto g = std::make_unique<GlobalDecl>();
        expect(Tk::Kw_global, "'global'");
        g->is_const = false;
        g->name = expect(Tk::Ident, "global name").text;
        expect(Tk::Colon, "':'");
        g->ty = parse_type();
        if (accept(Tk::Assign)) g->init = parse_expr();
        g->loc = loc(peek());
        expect(Tk::Semicolon, "';'");
        return g;
    }

    // v0.5 live-module link declaration (docs/MODULES.md §6):
    //   link "foo.em" as foo;    -> load+register the .em bundle (is_file=true)
    //   link "foo" as foo;       -> link to an already-registered module (is_file=false)
    //   link "foo.em";           -> alias defaults to the file stem
    //   link "foo";              -> alias defaults to the module name
    // Distinct from textual `import "path";` (which inlines source pre-lex).
    std::unique_ptr<LinkDecl> parse_link() {
        auto ld = std::make_unique<LinkDecl>();
        const Token& t = peek();
        ld->loc = loc(t);
        expect(Tk::Kw_link, "'link'");
        const Token& target = expect(Tk::StringLit, "module name or .em path");
        ld->target = target.text;   // StringLit.text holds the decoded literal
        ld->is_file = ld->target.size() >= 3 &&
                      ld->target.compare(ld->target.size()-3, 3, ".em") == 0;
        if (accept(Tk::Kw_as)) {
            ld->alias = expect(Tk::Ident, "module alias").text;
        } else {
            // default alias: file stem (strip .em) or the module name itself
            if (ld->is_file) {
                auto pos = ld->target.find_last_of("/\\");
                std::string stem = (pos == std::string::npos) ? ld->target : ld->target.substr(pos+1);
                if (stem.size() >= 3 && stem.compare(stem.size()-3,3,".em")==0) stem.resize(stem.size()-3);
                ld->alias = stem;
            } else {
                ld->alias = ld->target;
            }
        }
        expect(Tk::Semicolon, "';'");
        return ld;
    }

    static void reject_layout_ann(const std::vector<Annotation>& anns, const char* kind) {
        for (const Annotation& a : anns) {
            if (a.name == "layout")
                throw ParseError(std::string("'@layout' is only valid on struct declarations, not on ") + kind, a.line, a.col);
        }
    }

    // Tier 1 script-side enum (docs/planning/plan_ENUMS.md Section 3.3 + §6):
    //   enum_decl := 'enum' IDENT (':' type)? '{' (variant (',' variant)* ','?)? '}'
    //   variant   := IDENT ('=' constexpr_int_expr)?
    // The explicit-value expr is parsed as a full parse_expr(); the
    // restriction to a compile-time integer constant is enforced by sema
    // (try_eval_const_i64), identical to how GlobalDecl::init and array
    // sizes are handled - the parser stays dumb. Trailing comma allowed.
    // The optional `: type` declares a TYPED enum (§6): the enum name becomes
    // Tier 1 namespace: `namespace Name { fn... global... struct... enum... }`.
    // Flattens the namespace body into the Program's existing vectors,
    // stamping each member's `ns` field with the namespace name. Sema
    // resolves `Name::member` against the qualified names.
    void parse_namespace() {
        expect(Tk::Kw_namespace, "'namespace'");
        auto name = expect(Tk::Ident, "namespace name").text;
        expect(Tk::LBrace, "'{' after namespace name");
        prog.namespaces.push_back({name, {peek().line, peek().col}});
        std::string prefix = name;
        struct NsScope { std::string& slot; std::string saved; ~NsScope() { slot = saved; } }
            ns_scope{cur_ns_, cur_ns_};
        cur_ns_ = prefix;
        while (!at(Tk::RBrace) && !at(Tk::Eof)) {
            // collect annotations (namespaces can contain @on_tick fns etc.)
            std::vector<Annotation> anns;
            while (at(Tk::At)) anns.push_back(parse_annotation());
            bool is_priv = accept(Tk::Kw_priv);
            bool is_constexpr = accept(Tk::Kw_constexpr);
            if (at(Tk::Kw_fn)) {
                auto fn = parse_func(std::move(anns));
                fn->is_exported = !is_priv;
                fn->is_constexpr = is_constexpr;
                fn->ns = prefix;
                prog.funcs.push_back(std::move(*fn));
            } else if (at(Tk::Kw_struct)) {
                auto sd = parse_struct(std::move(anns));
                sd->name = prefix + "::" + sd->name;  // qualify the struct name
                prog.structs.push_back(std::move(*sd));
            } else if (at(Tk::Kw_global) || at(Tk::Kw_const)) {
                reject_layout_ann(anns, "globals");
                if (!anns.empty()) throw ParseError("annotations on globals not supported v1", peek().line, peek().col);
                bool is_const = accept(Tk::Kw_const);
                if (!is_const) accept(Tk::Kw_global);
                auto g = std::make_unique<GlobalDecl>();
                g->name = expect(Tk::Ident, "global name").text;
                g->ns = prefix;
                expect(Tk::Colon, "':' after global name");
                g->ty = parse_type();
                if (accept(Tk::Assign)) g->init = parse_expr();
                else if (is_const) throw_const_no_init(g->name);
                fix_list_global(*g, is_const);
                g->is_const = is_const;
                g->loc = {peek().line, peek().col};
                expect(Tk::Semicolon, "';' after global");
                record_const(*g, is_const);
                prog.globals.push_back(std::move(*g));
            } else if (at(Tk::Kw_enum)) {
                reject_layout_ann(anns, "enums");
                if (!anns.empty()) throw ParseError("annotations on enums not supported v1", peek().line, peek().col);
                auto ed = parse_enum();
                ed->name = prefix + "::" + ed->name;  // qualify the enum name
                prog.enums.push_back(std::move(*ed));
            } else if (at(Tk::Kw_static_assert)) {
                reject_layout_ann(anns, "static_assert");
                if (!anns.empty()) throw ParseError("annotations on static_assert not supported v1", peek().line, peek().col);
                prog.static_asserts.push_back(parse_static_assert());
            } else if (at(Tk::Semicolon)) {
                adv();
            } else {
                throw ParseError("expected fn/struct/global/enum inside namespace", peek().line, peek().col);
            }
        }
        expect(Tk::RBrace, "'}' after namespace body");
    }

    // a real type backed by the named integer type. sema validates the
    // backing type is an integer. null backing_type = untyped (backward compat).
    std::unique_ptr<EnumDecl> parse_enum() {
        auto e = std::make_unique<EnumDecl>();
        expect(Tk::Kw_enum, "'enum'");
        e->name = expect(Tk::Ident, "enum name").text;
        e->loc = loc(toks[i-1]);
        if (at(Tk::Colon)) {
            adv();  // consume ':'
            e->backing_type = parse_type();
        }
        expect(Tk::LBrace, "'{'");
        if (!at(Tk::RBrace) && !at(Tk::Eof)) {
            do {
                const Token& v = expect(Tk::Ident, "enum variant name");
                EnumVariant ev;
                ev.name = v.text;
                ev.loc = loc(v);
                if (accept(Tk::LBrace)) {
                    // GA-LANG-13: payload enum variant `Variant { field: Type, ... }`
                    ev.has_payload = true;
                    while (!at(Tk::RBrace) && !at(Tk::Eof)) {
                        const Token& fn = expect(Tk::Ident, "variant field name");
                        expect(Tk::Colon, "':' after variant field name");
                        auto fty = parse_type();
                        ev.fields.push_back(EnumVariantField{fn.text, std::move(fty), loc(fn)});
                        if (!accept(Tk::Comma)) break;
                    }
                    expect(Tk::RBrace, "'}' after variant fields");
                }
                if (accept(Tk::Assign)) {
                    ev.explicit_value = parse_expr();
                }
                e->variants.push_back(std::move(ev));
            } while (accept(Tk::Comma) && !at(Tk::RBrace) && !at(Tk::Eof));
        }
        expect(Tk::RBrace, "'}'");
        return e;
    }

    // Tier 1 static_assert (docs/planning/plan_STATIC_ASSERT.md):
    //   static_assert ( expr , string_lit ) ;
    // `expr` is a full expression (sema folds it + checks it's a compile-time
    // bool constant via try_eval_const_bool, the same folder that powers
    // assert_eq_bool); `string_lit` is the message, carried verbatim. The
    // parser stays dumb about foldability — it just records the two pieces.
    // Used both inside a function body (parse_stmt wraps the result in a
    // StmtPtr) and at top level (parse_program pushes it to
    // prog.static_asserts). Produces NO runtime code in either position;
    // sema resolves it fully (true -> elided, false -> compile error with
    // msg, non-const -> compile error).
    StaticAssertStmt parse_static_assert() {
        const Token& t = peek();
        expect(Tk::Kw_static_assert, "'static_assert'");
        expect(Tk::LParen, "'('");
        StaticAssertStmt sa;
        sa.loc = loc(t);
        sa.cond = parse_expr();
        expect(Tk::Comma, "','");
        // The message is a string literal (raw or cooked). StringLit.text
        // holds the decoded literal body; a non-string token here is a parse
        // error so a malformed static_assert can never reach sema with a
        // missing/non-string message.
        const Token& msg = peek();
        if (msg.kind != Tk::StringLit && msg.kind != Tk::RawStringLit) {
            throw ParseError("static_assert message must be a string literal",
                             msg.line, msg.col);
        }
        sa.msg = msg.text;
        adv();
        expect(Tk::RParen, "')'");
        expect(Tk::Semicolon, "';'");
        return sa;
    }

    // --- expressions (precedence climbing) ---
    ExprPtr parse_expr() {
        DepthGuard dg(expr_depth, MAX_EXPR_DEPTH, peek());
        return parse_assign();
    }

    ExprPtr parse_assign() {
        DepthGuard dg(expr_depth, MAX_EXPR_DEPTH, peek());
        ExprPtr lhs = parse_ternary();
        Tk k = peek().kind;
        std::optional<BinExpr::Op> cop;
        switch (k) {
        case Tk::Assign: break;
        case Tk::PlusAssign: cop = BinExpr::Op::Add; break;
        case Tk::MinusAssign: cop = BinExpr::Op::Sub; break;
        case Tk::StarAssign: cop = BinExpr::Op::Mul; break;
        case Tk::SlashAssign: cop = BinExpr::Op::Div; break;
        case Tk::PercentAssign: cop = BinExpr::Op::Mod; break;
        // bitwise / shift compound assignments (new): these let @obf("mba")
        // be exercised on the compound-assignment path for And/Or/Xor/Shl/Shr.
        case Tk::AmpAssign: cop = BinExpr::Op::And; break;
        case Tk::PipeAssign: cop = BinExpr::Op::Or; break;
        case Tk::CaretAssign: cop = BinExpr::Op::Xor; break;
        case Tk::ShlAssign: cop = BinExpr::Op::Shl; break;
        case Tk::ShrAssign: cop = BinExpr::Op::Shr; break;
        default: return lhs;
        }
        adv();
        ExprPtr rhs = parse_assign();
        auto a = std::make_unique<AssignExpr>();
        a->loc = lhs->loc;
        a->target = std::move(lhs);
        a->compound = cop;
        a->value = std::move(rhs);
        return a;
    }

    ExprPtr parse_ternary() {
        DepthGuard dg(expr_depth, MAX_EXPR_DEPTH, peek());
        ExprPtr c = parse_or();
        if (!accept(Tk::Question)) return c;
        ExprPtr t = parse_expr();
        expect(Tk::Colon, "':'");
        ExprPtr e = parse_ternary();
        auto r = std::make_unique<TernaryExpr>();
        r->loc = c->loc; r->cond = std::move(c); r->then_e = std::move(t); r->else_e = std::move(e);
        return r;
    }

    static BinExpr::Op bin_of(Tk k) {
        switch (k) {
        case Tk::Plus: return BinExpr::Op::Add; case Tk::Minus: return BinExpr::Op::Sub;
        case Tk::Star: return BinExpr::Op::Mul; case Tk::Slash: return BinExpr::Op::Div;
        case Tk::Percent: return BinExpr::Op::Mod;
        case Tk::Amp: return BinExpr::Op::And; case Tk::Pipe: return BinExpr::Op::Or;
        case Tk::Caret: return BinExpr::Op::Xor;
        case Tk::Shl: return BinExpr::Op::Shl; case Tk::Shr: return BinExpr::Op::Shr;
        case Tk::Eq: return BinExpr::Op::Eq; case Tk::Neq: return BinExpr::Op::Neq;
        case Tk::Lt: return BinExpr::Op::Lt; case Tk::Le: return BinExpr::Op::Le;
        case Tk::Gt: return BinExpr::Op::Gt; case Tk::Ge: return BinExpr::Op::Ge;
        case Tk::AndAnd: return BinExpr::Op::LAnd; case Tk::OrOr: return BinExpr::Op::LOr;
        default: return BinExpr::Op::Add; // unreachable; caller checks
        }
    }

    // How tightly a binary operator binds: `||` 1, `&&` 2, `^` 3, `|` 4, `&` 5, `== !=` 6, `< <= > >=` 7, `<< >>` 8, `+ -` 9, `* / %` 10; 0: not one.
    static int binds(Tk k) {
        switch (k) {
        case Tk::OrOr: return 1;
        case Tk::AndAnd: return 2;
        case Tk::Caret: return 3;
        case Tk::Pipe: return 4;
        case Tk::Amp: return 5;
        case Tk::Eq: case Tk::Neq: return 6;
        case Tk::Lt: case Tk::Le: case Tk::Gt: case Tk::Ge: return 7;
        case Tk::Shl: case Tk::Shr: return 8;
        case Tk::Plus: case Tk::Minus: return 9;
        case Tk::Star: case Tk::Slash: case Tk::Percent: return 10;
        default: return 0;
        }
    }
    // Operands joined by operators that bind at least as tightly as `least` (1 or more), all left-associative. One loop instead of a function per
    // level: a lone operand (nearly every expression) is one call and one look at the next token, not ten of each.
    ExprPtr parse_binary(int least) {
        ExprPtr lhs = parse_cast();
        for (int level; (level = binds(peek().kind)) >= least;) {
            const Tk op = adv().kind;
            ExprPtr rhs = parse_binary(level + 1);
            auto b = std::make_unique<BinExpr>();
            b->loc = lhs->loc; b->op = bin_of(op); b->lhs = std::move(lhs); b->rhs = std::move(rhs);
            lhs = std::move(b);
        }
        return lhs;
    }
    ExprPtr parse_or()  { return parse_binary(1); }
    ExprPtr parse_add() { return parse_binary(9); }

    ExprPtr parse_cast() {
        ExprPtr e = parse_unary();
        while (at(Tk::Kw_as)) {
            adv();
            auto t = parse_type();
            auto c = std::make_unique<CastExpr>();
            c->loc = e->loc; c->operand = std::move(e); c->to = std::move(t);
            e = std::move(c);
        }
        // sizeof(T) / offsetof(T, field) handled in primary (prefix kw), but also allow
        // trailing sizeof? No - sizeof is prefix-only per grammar. Skip.
        return e;
    }

    ExprPtr parse_unary() {
        DepthGuard dg(expr_depth, MAX_EXPR_DEPTH, peek());
        Tk k = peek().kind;
        if (k==Tk::Minus || k==Tk::Not || k==Tk::Tilde) {
            adv();
            ExprPtr e = parse_unary();
            auto u = std::make_unique<UnaryExpr>();
            u->loc = e->loc;
            u->op = (k==Tk::Minus)?UnaryExpr::Op::Neg : (k==Tk::Not)?UnaryExpr::Op::Not : UnaryExpr::Op::BitNot;
            u->operand = std::move(e);
            return u;
        }
        // v1.0 Tier 2 (docs/planning/plan_FUNCTION_REFS.md §3.1): prefix `&` takes a function
        // handle. `&fn_name` is a compile-time reification (sema bakes the slot
        // as an i64 literal), not a runtime deref. Parse the operand as unary so
        // `&&fib`-style nesting is structurally parseable then rejected by sema.
        //
        // v1.0 Tier 2 cross-module handles: `&mod::fn` (no call parens) is a
        // cross-module handle. Detect Ident `::` Ident NOT followed by `(` and
        // build a FnHandleExpr with is_cross_module=true directly — the operand
        // is null for this form (sema resolves module_alias+fn_name against the
        // host ModuleExportTable). `&mod::fn(args)` would parse `mod::fn(args)`
        // as a cross-module CALL (the `::` postfix + `(` case) and wrap THAT in
        // a FnHandleExpr; sema rejects it (operand is a CallExpr, not an Ident).
        if (k==Tk::Amp) {
            adv();
            if (peek().kind==Tk::Ident && peek(1).kind==Tk::DoubleColon
                && peek(2).kind==Tk::Ident && peek(3).kind!=Tk::LParen) {
                auto h = std::make_unique<FnHandleExpr>();
                h->loc = loc(peek());
                h->is_cross_module = true;
                h->module_alias = peek().text;
                adv();  // consume module alias Ident
                adv();  // consume '::'
                h->fn_name = peek().text;
                adv();  // consume fn name Ident
                return h;
            }
            ExprPtr e = parse_unary();
            auto h = std::make_unique<FnHandleExpr>();
            h->loc = e->loc;
            h->operand = std::move(e);
            return h;
        }
        if (k==Tk::Star) {
            // Tier 3 GC reference dereference: `*expr` (rvalue or lvalue).
            Loc l = loc(peek());
            adv();
            ExprPtr e = parse_unary();
            auto d = std::make_unique<DerefExpr>();
            d->loc = l;
            d->operand = std::move(e);
            return d;
        }
        // prefix ++/-- desugars to assign
        if (k==Tk::Inc || k==Tk::Dec) {
            adv();
            ExprPtr e = parse_unary();
            auto a = std::make_unique<AssignExpr>();
            a->loc = e->loc; a->target = std::move(e);
            a->compound = (k==Tk::Inc)?BinExpr::Op::Add:BinExpr::Op::Sub;
            auto one = std::make_unique<IntLit>(); one->loc = a->loc; one->v = 1;
            a->value = std::move(one);
            return a;
        }
        return parse_postfix();
    }

    ExprPtr parse_postfix() {
        ExprPtr e = parse_primary();
        for (;;) {
            Tk k = peek().kind;
            if (k==Tk::DoubleColon) {
                // v0.5 cross-module selector `mod::fn`. The base `e` must be an
                // Ident (the module alias); build a CallExpr with module_alias
                // set + the fn name, args filled by the following `(` case.
                //
                // Tier 1 enums (docs/planning/plan_ENUMS.md Section 3.5): `E::A` (a value, no
                // parens) is a NEW postfix `::` outcome that is NOT a call. The
                // one-token lookahead split is: `::` + Ident + not-`(` = enum
                // variant access (EnumAccessExpr); `::` + Ident + `(` = the
                // existing `mod::fn(args)` cross-module call path, unchanged.
                auto id = ast_as<Ident*>(e.get());
                if (!id) throw ParseError("'::' must follow a module alias name", peek().line, peek().col);
                adv(); // '::'
                const Token& fn = expect(Tk::Ident, "name after '::'");
                if (at(Tk::LParen)) {
                    // mod::fn(args) - cross-module call. Hand the half-built
                    // CallExpr to the next iteration's '(' case below.
                    auto c = std::make_unique<CallExpr>();
                    c->loc = e->loc;
                    c->module_alias = id->name;
                    c->name = fn.text;
                    e = std::move(c);
                    continue;  // the next iteration handles '(' (args)
                }
                // E::A - enum variant access (a value, no call). sema rewrites
                // this to an IntLit in place (docs/planning/plan_ENUMS.md Section 4.2/5).
                auto ea = std::make_unique<EnumAccessExpr>();
                ea->loc = e->loc;
                if (at(Tk::DoubleColon)) {
                    // GA-LANG-03: M::E::B - namespaced enum variant. Namespaces
                    // do not nest, so exactly three segments and no call.
                    adv(); // second '::'
                    const Token& var = expect(Tk::Ident, "variant name after '::'");
                    if (at(Tk::LParen))
                        throw ParseError("'" + id->name + "::" + fn.text + "::" + var.text +
                                         "(...)': namespaces do not nest; a call takes one qualifier",
                                         e->loc.line, e->loc.col);
                    if (at(Tk::DoubleColon))
                        throw ParseError("namespaces do not nest: '" + id->name + "::" + fn.text + "::" +
                                         var.text + "::...'", peek().line, peek().col);
                    ea->enum_name = id->name + "::" + fn.text;
                    ea->variant = var.text;
                } else {
                    // two segments: bare E inside namespace M means M::E when declared
                    ea->enum_name = qualify_type(id->name, /*enum_only=*/true);
                    ea->variant = fn.text;
                }
                e = std::move(ea);
                continue;
            }
            if (k==Tk::LParen) {
                // call: e(args). Three forms:
                //   name(args)            - free function call (name is an Ident)
                //   obj.method(args)      - method-call sugar; e is a FieldExpr,
                //                          desugars to method(obj, args) with the
                //                          receiver as arg[0] (docs/spec/BINDING_API.md Section 3)
                //   mod::fn(args)         - cross-module call; e is already a CallExpr
                //                          with module_alias set (built by the '::' case above)
                std::unique_ptr<CallExpr> c;
                if (ast_as<CallExpr*>(e.get())) {
                    // mod::fn(args): take the half-built CallExpr, fill its args.
                    c = std::unique_ptr<CallExpr>(static_cast<CallExpr*>(e.release()));
                } else if (auto id = ast_as<Ident*>(e.get())) {
                    c = std::make_unique<CallExpr>();
                    c->name = id->name; c->loc = e->loc;
                } else if (auto fld = ast_as<FieldExpr*>(e.get())) {
                    c = std::make_unique<CallExpr>();
                    c->name = fld->field; c->loc = e->loc;
                    c->receiver = std::move(fld->base);
                } else {
                    // v1.0 Tier 2 first-class call (docs/planning/plan_FUNCTION_REFS.md §3.2):
                    // <expr>(args) where <expr> is none of the three named forms
                    // above — a call through a RUNTIME i64 handle. Sema types the
                    // target as a fn handle; codegen validates it against the
                    // registered-fn allowlist before dispatch (REDSHELL guard #6).
                    // Lifts the old `throw "call target must be..."` that V2
                    // (i64-as-call-target) turned into a sema error.
                    c = std::make_unique<CallExpr>();
                    c->loc = e->loc;
                    c->name.clear();                  // empty name = not a named call
                    c->indirect_target = std::move(e); // the runtime handle
                }
                adv(); // '('
                if (!at(Tk::RParen)) {
                    do { c->args.push_back(parse_expr()); } while (accept(Tk::Comma));
                }
                expect(Tk::RParen, "')'");
                if (c->name.compare(0, 8, "__ember_") == 0) prog.hidden_name_calls.push_back({c->name, c->loc, c.get()});
                e = std::move(c);
            } else if (k==Tk::LBracket) {
                adv(); // '['
                // arr[..] whole-array view (docs/spec/COMPILER_PIPELINE.md Section 2 view_suffix)
                // and GA-LANG-04 sub-slices arr[lo..hi], arr[lo..], arr[..hi].
                ExprPtr lo, hi;
                if (!at(Tk::DotDot)) lo = parse_expr();
                if (at(Tk::DotDot)) {
                    adv(); // '..'
                    if (!at(Tk::RBracket)) hi = parse_expr();
                    expect(Tk::RBracket, "']'");
                    auto v = std::make_unique<ViewExpr>(); v->loc = e->loc; v->base = std::move(e);
                    v->lo = std::move(lo); v->hi = std::move(hi);
                    e = std::move(v);
                } else {
                    std::vector<ExprPtr> more;
                    while (accept(Tk::Comma)) more.push_back(parse_expr());   // grid[x, y, z]
                    expect(Tk::RBracket, "']'");
                    auto x = std::make_unique<IndexExpr>(); x->loc = e->loc; x->base = std::move(e); x->index = std::move(lo);
                    x->more = std::move(more);
                    e = std::move(x);
                }
            } else if (k==Tk::Dot) {
                adv();
                std::string f = expect(Tk::Ident, "field name").text;
                auto fl = std::make_unique<FieldExpr>(); fl->loc = e->loc; fl->base = std::move(e); fl->field = f;
                e = std::move(fl);
            } else if (k==Tk::Inc || k==Tk::Dec) {
                // postfix ++/-- shares assignment lowering but preserves the old value.
                adv();
                auto a = std::make_unique<AssignExpr>();
                a->loc = e->loc; a->target = std::move(e); a->postfix = true;
                a->compound = (k==Tk::Inc)?BinExpr::Op::Add:BinExpr::Op::Sub;
                auto one = std::make_unique<IntLit>(); one->loc = a->loc; one->v = 1;
                a->value = std::move(one);
                e = std::move(a);
            } else break;
        }
        return e;
    }

    // Maps a (line,col) reported by a sub-lex/sub-parse of an f-string
    // interpolation's substring (numbered from 1,1 for that substring) back
    // into the outer file's coordinates, given the substring's own starting
    // position (base_line,base_col) in the outer file.
    static Loc remap_loc(uint32_t base_line, uint32_t base_col, uint32_t sub_line, uint32_t sub_col) {
        if (sub_line <= 1) return {base_line, uint32_t(base_col + sub_col - 1)};
        return {base_line + (sub_line - 1), sub_col};
    }

    // Splits a raw (brace/quote-aware, un-decoded - see the lexer's
    // FStringLit scan) f-string body into alternating literal-text and
    // {expr} segments, desugaring to a left-associative '+' chain over
    // StringLit segments and __fstring_to_string-wrapped interpolated
    // segments (Item D). Reuses the fully-working `string + string` concat
    // pipeline (sema's BinExpr overload dispatch, codegen's overload-call
    // emission) with zero sema/codegen changes for the "glue" itself - see
    // sema.cpp's __fstring_to_string special case for how each wrapper gets
    // resolved to the right string_from_* native once its inner
    // sub-expression's type is known.
    ExprPtr build_fstring_expr(const std::string& body, uint32_t ftok_line, uint32_t ftok_col) {
        std::vector<ExprPtr> segments;
        size_t n = body.size(), pos = 0;
        uint32_t line = ftok_line, col = ftok_col + 2; // +2 skips the leading f"
        std::string lit;
        uint32_t lit_line = line, lit_col = col;

        auto step = [&](char ch) { if (ch == '\n') { ++line; col = 1; } else { ++col; } ++pos; };
        auto flush_literal = [&]() {
            auto s = std::make_unique<StringLit>();
            s->loc = {lit_line, lit_col};
            s->s = lit;
            segments.push_back(std::move(s));
            lit.clear();
        };

        while (pos < n) {
            char ch = body[pos];
            if (ch != '{') {
                if (lit.empty()) { lit_line = line; lit_col = col; }
                lit.push_back(ch);
                step(ch);
                continue;
            }
            if (!lit.empty()) flush_literal();
            step(ch); // consume '{' (already de-doubled by the lexer at depth 0, so this is always a real interpolation start)
            uint32_t expr_line = line, expr_col = col; // first char of the sub-expression
            int depth = 1;
            size_t expr_start = pos;
            while (pos < n && depth > 0) {
                char c2 = body[pos];
                if (c2 == '"') {
                    // skip a nested string literal's raw span verbatim
                    step(c2);
                    while (pos < n && body[pos] != '"') {
                        if (body[pos] == '\\' && pos + 1 < n) { step(body[pos]); step(body[pos]); }
                        else step(body[pos]);
                    }
                    if (pos < n) step(body[pos]); // closing quote
                    continue;
                }
                if (c2 == '{') { ++depth; step(c2); continue; }
                if (c2 == '}') { --depth; if (depth == 0) break; step(c2); continue; }
                step(c2);
            }
            if (pos >= n || depth != 0)
                throw ParseError("unterminated interpolation in f-string", expr_line, expr_col);
            std::string sub = body.substr(expr_start, pos - expr_start);
            step(body[pos]); // consume the matching '}'
            // GA-LANG-16: `{expr:spec}`. The spec starts at the first ':' outside any bracket or quote that no
            // `?` of a ternary claims (`{a ? b : c}` has none); `::` belongs to a namespace path.
            std::string fspec; bool has_fspec = false;
            {
                int nest = 0, pend_q = 0;
                for (size_t k = 0; k < sub.size(); ++k) {
                    const char ch = sub[k];
                    if (ch == '"' || ch == '\'') {
                        for (++k; k < sub.size() && sub[k] != ch; ++k) if (sub[k] == '\\') ++k;
                        continue;
                    }
                    if (ch == '(' || ch == '[' || ch == '{') ++nest;
                    else if (ch == ')' || ch == ']' || ch == '}') --nest;
                    else if (nest == 0 && ch == '?') ++pend_q;
                    else if (nest == 0 && ch == ':') {
                        if (k + 1 < sub.size() && sub[k + 1] == ':') { ++k; continue; }
                        if (pend_q > 0) { --pend_q; continue; }
                        fspec = sub.substr(k + 1); sub.resize(k); has_fspec = true; break;
                    }
                }
            }

            if (fstring_depth + 1 > MAX_FSTRING_DEPTH)
                throw ParseError("f-strings nested too deeply (more than " +
                                 std::to_string(MAX_FSTRING_DEPTH) + " levels)",
                                 expr_line, expr_col);
            auto lr = tokenize(sub, "<fstring>");
            { std::string().swap(sub); }   // F113: drop the copy before recursing
            if (!lr.ok) {
                Loc rl = remap_loc(expr_line, expr_col, lr.err_line, lr.err_col);
                throw ParseError(std::string("in f-string interpolation: ") + lr.error, rl.line, rl.col);
            }
            // the tokens take their place in the whole source, so every node (and every later message:
            // `f"{nn}"` -> undefined name at the f-string, not at 1:1) carries a real position
            for (auto& tk : lr.toks) { Loc rl = remap_loc(expr_line, expr_col, tk.line, tk.col); tk.line = rl.line; tk.col = rl.col; }
            P sub_p; sub_p.toks = std::move(lr.toks);
            sub_p.ns_types_ = ns_types_; sub_p.ns_enums_ = ns_enums_;
            sub_p.tc_structs_ = tc_structs_; sub_p.tc_names_ = tc_names_; sub_p.cur_ns_ = cur_ns_;
            sub_p.const_sizes_ = const_sizes_; sub_p.shadow_refs_ = shadow_refs_;
            sub_p.local_scopes_ = local_scopes_;
            // F113: the nested parse continues the parent's nesting budgets.
            sub_p.lambda_counter = lambda_counter;
            sub_p.expr_depth = expr_depth;
            sub_p.type_depth = type_depth;
            sub_p.fstring_depth = fstring_depth + 1;
            ExprPtr sub_expr;
            try {
                sub_expr = sub_p.parse_expr();
            } catch (ParseError& pe) {
                throw ParseError(pe.what(), pe.line, pe.col);
            }
            lambda_counter = sub_p.lambda_counter;
            for (auto& lf : sub_p.prog.funcs)
                prog.funcs.push_back(std::move(lf));
            for (auto& qr : sub_p.prog.qualified_type_refs)
                prog.qualified_type_refs.push_back({qr.name, qr.loc});
            for (auto& hc : sub_p.prog.hidden_name_calls)
                prog.hidden_name_calls.push_back({hc.name, hc.loc, hc.call});
            for (auto& ss : sub_p.prog.size_shadow_refs)
                prog.size_shadow_refs.push_back(std::move(ss));
            if (sub_p.i != sub_p.toks.size() - 1) {
                const Token& trailing = sub_p.peek();
                Loc rl{trailing.line, trailing.col};
                throw ParseError("unexpected trailing content in f-string interpolation", rl.line, rl.col);
            }

            // Wrapped unconditionally (even if already a `string`) - sema
            // resolves this sentinel to a real converter or a trivial
            // identity passthrough once the sub-expression's type is known;
            // this keeps the parser from needing to know types at all.
            auto call = std::make_unique<CallExpr>();
            call->name = "__fstring_to_string";
            call->loc = {expr_line, expr_col};
            call->args.push_back(std::move(sub_expr));
            if (has_fspec) {   // the format spec rides along as a string literal; sema reads it
                auto sp = std::make_unique<StringLit>();
                sp->loc = {expr_line, expr_col}; sp->s = fspec;
                call->args.push_back(std::move(sp));
            }
            segments.push_back(std::move(call));
        }
        if (!lit.empty()) flush_literal();
        if (segments.empty()) {
            auto s = std::make_unique<StringLit>();
            s->loc = {ftok_line, ftok_col};
            s->s = "";
            return s;
        }
        ExprPtr result = std::move(segments[0]);
        for (size_t k = 1; k < segments.size(); ++k) {
            auto b = std::make_unique<BinExpr>();
            b->loc = result->loc; b->op = BinExpr::Op::Add;
            b->lhs = std::move(result); b->rhs = std::move(segments[k]);
            result = std::move(b);
        }
        return result;
    }

    ExprPtr parse_primary() {
        const Token& t = peek();
        switch (t.kind) {
        case Tk::IntLit: { auto e=std::make_unique<IntLit>(); e->loc=loc(t); e->v=t.ivalue; e->wide=t.wide; e->is_char=t.is_char; adv(); return e; }
        case Tk::FloatLit: { auto e=std::make_unique<FloatLit>(); e->loc=loc(t); e->v=t.fvalue; e->is_f32=t.f32_suffix; adv(); return e; }
        case Tk::BoolLit: { auto e=std::make_unique<BoolLit>(); e->loc=loc(t); e->v=t.bvalue; adv(); return e; }
        case Tk::Kw_null: { auto e=std::make_unique<NullLit>(); e->loc=loc(t); adv(); return e; }
        case Tk::Kw_new: {
            // Tier 3 script-visible GC heap allocation:
            //   new Type { field: expr, ... }   (braced struct init)
            //   new Type(arg0, arg1, ...)       (positional struct / scalar box init)
            Loc l = loc(t);
            adv();
            auto ne = std::make_unique<NewExpr>();
            ne->loc = l;
            ne->alloc_ty = parse_type();
            if (accept(Tk::LBrace)) {
                ne->is_braced = true;
                if (!at(Tk::RBrace)) {
                    do {
                        if (at(Tk::RBrace)) break;
                        std::string fname = expect(Tk::Ident, "field name").text;
                        expect(Tk::Colon, "':'");
                        ExprPtr fval = parse_expr();
                        ne->fields.emplace_back(std::move(fname), std::move(fval));
                    } while (accept(Tk::Comma));
                }
                expect(Tk::RBrace, "'}'");
            } else if (accept(Tk::LParen)) {
                ne->is_braced = false;
                if (!at(Tk::RParen)) {
                    do {
                        ne->args.push_back(parse_expr());
                    } while (accept(Tk::Comma));
                }
                expect(Tk::RParen, "')'");
            } else {
                throw ParseError("expected '{' or '(' after type in 'new' expression", peek().line, peek().col);
            }
            return ne;
        }
        case Tk::StringLit:
        case Tk::RawStringLit: { auto e=std::make_unique<StringLit>(); e->loc=loc(t); e->s=t.text; adv(); return e; }
        // F113: pass the token text by reference (toks is never modified
        // during a parse and adv() only bumps the index) instead of holding
        // another full copy of the f-string body alive per nesting level.
        case Tk::FStringLit: { uint32_t l=t.line, cc=t.col; const std::string& body=t.text; adv(); return build_fstring_expr(body, l, cc); }
        case Tk::DoubleColon: {
            // Root-qualified top-level struct literal `::P { ... }` or enum variant `::E::V`.
            Loc l = loc(t);
            adv(); // leading '::'
            const Token& nt = expect(Tk::Ident, "type name after '::'");
            if (at(Tk::DoubleColon)) {
                adv(); // second '::'
                const Token& var = expect(Tk::Ident, "variant name after '::'");
                if (at(Tk::DoubleColon))
                    throw ParseError("namespaces do not nest: '::" + nt.text + "::" + var.text + "::...'",
                                     peek().line, peek().col);
                if (accept(Tk::LBrace)) {
                    auto sl = std::make_unique<StructLit>();
                    sl->loc = l;
                    sl->type_name = nt.text + "::" + var.text;
                    if (!at(Tk::RBrace)) {
                        do {
                            std::string fname = expect(Tk::Ident, "field name").text;
                            expect(Tk::Colon, "':'");
                            ExprPtr fval = parse_expr();
                            sl->fields.emplace_back(std::move(fname), std::move(fval));
                        } while (accept(Tk::Comma) && !at(Tk::RBrace));
                    }
                    expect(Tk::RBrace, "'}'");
                    return sl;
                }
                auto ea = std::make_unique<EnumAccessExpr>();
                ea->loc = l;
                ea->enum_name = nt.text;
                ea->variant = var.text;
                return ea;
            }
            if (at(Tk::LParen)) {
                auto c = std::make_unique<CallExpr>();
                c->loc = l;
                c->name = nt.text;
                c->root_qualified = true;
                return c;
            }
            if (!at(Tk::LBrace))
                throw ParseError("expected '(' or '{' after '::" + nt.text + "' or '::Variant' for enum access",
                                 peek().line, peek().col);
            adv(); // '{'
            auto sl = std::make_unique<StructLit>();
            sl->loc = l;
            sl->type_name = nt.text;
            if (!at(Tk::RBrace)) {
                do {
                    std::string fname = expect(Tk::Ident, "field name").text;
                    expect(Tk::Colon, "':'");
                    ExprPtr fval = parse_expr();
                    sl->fields.emplace_back(std::move(fname), std::move(fval));
                } while (accept(Tk::Comma));
            }
            expect(Tk::RBrace, "'}'");
            return sl;
        }
        case Tk::Ident: {
            std::string name = t.text;
            Loc l = loc(t);
            bool qual_lit = at_qualified_brace();
            if (qual_lit) {
                // GA-LANG-03: `M::P { ... }`. As safe as the bare `Ident {` rule
                // below: if/while/for/for-each/switch/match all parenthesise
                // their expression, and a match pattern or guard is followed by `=>`.
                name = read_qualified_name();
                prog.qualified_type_refs.push_back({name, l});
            } else {
                adv();
                name = qualify_type(name);
            }
            if (at(Tk::LBrace)) {
                // struct literal: TypeName { field: expr, field: expr, ... }
                // Unambiguous in this grammar: every other place an
                // identifier precedes a block (if/while/for/switch bodies)
                // has an intervening ')' that breaks the adjacency.
                adv(); // '{'
                auto sl = std::make_unique<StructLit>();
                sl->loc = l;
                sl->type_name = name;
                if (!at(Tk::RBrace)) {
                    do {
                        std::string fname = expect(Tk::Ident, "field name").text;
                        expect(Tk::Colon, "':'");
                        ExprPtr fval = parse_expr();
                        sl->fields.emplace_back(std::move(fname), std::move(fval));
                    } while (accept(Tk::Comma) && !at(Tk::RBrace));
                }
                expect(Tk::RBrace, "'}'");
                return sl;
            }
            auto e = std::make_unique<Ident>(); e->loc = l; e->name = t.text;
            return e;
        }
        case Tk::LParen: { adv(); ExprPtr e=parse_expr(); expect(Tk::RParen,"')'"); return e; }
        case Tk::LBracket: {
            // Array literal `[ expr, expr, ... ]` (chunk c2): a `[` in the
            // PRIMARY position constructs an array literal. The EXISTING `[`
            // in parse_postfix stays the index/view operator - that one only
            // fires AFTER a primary has been parsed, so `arr[0]` still
            // indexes and `[1,2,3][0]` is an ArrayLit primary followed by a
            // postfix index. This mirrors how `(` is grouping (primary) vs
            // call (postfix). Empty `[]` is left for sema to reject (v1
            // requires a declared target type, never infers from elements).
            uint32_t l = t.line, c = t.col;
            adv(); // '['
            auto al = std::make_unique<ArrayLit>();
            al->loc = {l, c};
            if (!at(Tk::RBracket)) {
                al->elements.push_back(parse_expr());
                if (at(Tk::Semicolon)) {
                    // Repeat literal `[v; N]`: only directly after the first element.
                    const Token semi = peek();
                    adv();
                    if (at(Tk::Ident)) {
                        al->repeat = parse_size("repeat count");
                    } else {
                        if (!at(Tk::IntLit) || peek().ivalue < 1 || peek().ivalue > (int64_t)UINT32_MAX)
                            throw ParseError("repeat count must be a positive integer literal or the name of an "
                                             "integer const declared earlier", semi.line, semi.col);
                        al->repeat = (uint32_t)peek().ivalue;
                        adv();
                    }
                } else {
                    while (accept(Tk::Comma)) al->elements.push_back(parse_expr());
                }
            }
            expect(Tk::RBracket, "']'");
            return al;
        }
        case Tk::Kw_sizeof: { adv(); expect(Tk::LParen,"'('"); auto ty=parse_type(); expect(Tk::RParen,"')'"); auto e=std::make_unique<SizeofExpr>(); e->loc=loc(t); e->ty=std::move(ty); return e; }
        case Tk::Kw_offsetof: {
            adv(); expect(Tk::LParen,"'('"); auto ty=parse_type(); expect(Tk::Comma,"','");
            std::string field = expect(Tk::Ident, "field name").text; expect(Tk::RParen,"')'");
            auto e=std::make_unique<OffsetofExpr>(); e->loc=loc(t); e->ty=std::move(ty); e->field=std::move(field); return e;
        }
        case Tk::Kw_fn: {
            // #20 lambda expression: `fn(params) -> ret { body }` in an
            // expression position. A `fn` here is unambiguously a lambda (a
            // fn DECLARATION only appears at top level / in a namespace, never
            // in parse_primary). Build a synthetic FuncDecl `__lambda_N` for
            // the body, add it to prog.funcs (so the host's slot-assignment +
            // compile loop picks it up), and keep a LambdaExpr referencing it.
            // The body is MOVED into the synthetic fn (the lambda owns it from
            // here); the LambdaExpr keeps a COPY only for sema's capture scan
            // (sema reads captures off the LambdaExpr, then checks the
            // synthetic fn's body directly).
            uint32_t l = t.line, c = t.col;
            adv();  // 'fn'
            // #20 by-reference capture: an optional capture list `[&x, &y, z]`
            // between the `fn` keyword and the param `(`. A `&` prefix marks a
            // by-ref capture (the env slot holds a POINTER to the variable's
            // storage, so post-capture mutations are visible + body writes
            // mutate the original); a bare name is an explicit by-value
            // capture (redundant with the implicit by-value walk, but allowed
            // for clarity). Absent the list, ALL captures are implicit by-value
            // (the pre-existing behavior, byte-identical). The list ONLY names
            // by-ref captures here (ref_capture_names); bare by-value names are
            // accepted syntactically but not recorded (the implicit walk finds
            // them). This keeps the grammar unambiguous: a `[` here can ONLY be
            // a capture list (an array literal `[` never follows the `fn`
            // keyword), and a `fn` type (`fn(i64)->i64`) is parsed in
            // parse_type, not here, so the list never interferes with types.
            std::vector<std::string> ref_caps;
            if (at(Tk::LBracket)) {
                adv();  // '['
                if (!at(Tk::RBracket)) {
                    do {
                        bool by_ref = accept(Tk::Amp);  // optional '&'
                        std::string cname = expect(Tk::Ident, "capture name in lambda capture list").text;
                        if (by_ref) ref_caps.push_back(cname);
                    } while (accept(Tk::Comma));
                }
                expect(Tk::RBracket, "']' to close lambda capture list");
            }
            ScopeGuard lam_scope(local_scopes_);
            expect(Tk::LParen, "'(' after 'fn'");
            std::vector<Param> params;
            if (!at(Tk::RParen)) {
                do {
                    Param p = parse_param();
                    record_local(p.name);
                    params.push_back(std::move(p));
                } while (accept(Tk::Comma));
            }
            expect(Tk::RParen, "')'");
            std::shared_ptr<Type> ret;
            if (accept(Tk::Arrow)) {
                ret = parse_type();
            } else {
                ret = std::make_shared<Type>(type_void());
            }
            Block body = parse_block();
            std::string name = "__lambda_" + std::to_string(lambda_counter++);
            // synthetic FuncDecl: is_lambda=true, no env param yet (sema
            // prepends __env once captures are known). is_exported=false so it
            // is NOT published to other modules (a lambda is module-private).
            FuncDecl lf;
            lf.name = name;
            lf.params = params;        // copy: LambdaExpr also keeps the declared params
            lf.ret = ret;
            lf.body = std::move(body); // body owned by the synthetic fn
            lf.loc = {l, c};
            lf.is_exported = false;
            lf.is_lambda = true;
            lf.lex_ns = cur_ns_;
            prog.funcs.push_back(std::move(lf));
            auto le = std::make_unique<LambdaExpr>();
            le->loc = {l, c};
            le->params = params;       // declared params (sans env)
            le->ret = ret;
            le->synthetic_fn_name = name;
            le->ref_capture_names = std::move(ref_caps);  // #20 by-ref capture
            // The body lives on the synthetic FuncDecl (prog.funcs.back());
            // sema walks it there for the capture scan + body check.
            return le;
        }
        default:
            if (t.kind == Tk::Kw_match)
                throw ParseError("`match` is a statement and gives no value: set the variable inside the arms, like "
                                 "`match (n) { 1 | 2 => { v = 10; }, _ => { v = 0; } }`", t.line, t.col);
            throw ParseError(std::string("unexpected token '")+tok_spelling(t.kind)+"'", t.line, t.col);
        }
    }

    // --- statements ---
    // parses `let|const [mut] NAME [: TYPE] [= EXPR] ;` (the leading
    // keyword token `t` has already been peeked but not consumed). Shared by
    // the top-level let-statement and a `for` loop's init clause.
    // Bindings are immutable by default (Rust-style) - `mut` opts a `let`
    // into reassignment; `const` is already immutable, so `const mut`
    // is a contradiction and rejected.
    std::unique_ptr<LetStmt> parse_let_stmt(const Token& t) {
        auto s = std::make_unique<LetStmt>();
        s->is_auto = false;
        bool explicit_const = (t.kind==Tk::Kw_const);
        adv();
        bool is_mut = accept(Tk::Kw_mut);
        if (explicit_const && is_mut)
            throw ParseError("'const' cannot be combined with 'mut' - a const binding is already immutable", t.line, t.col);
        s->is_const = !is_mut;
        s->const_kw = explicit_const;
        s->name = expect(Tk::Ident, "variable name").text;
        if (accept(Tk::Colon)) {
            s->ty = parse_type();
        } else {
            // no ':TYPE' given on `let`/`const` - infer from the initializer
            // (is_auto means "no declared type; infer from init").
            s->is_auto = true;
        }
        s->loc = loc(t);
        // explicitly-typed `let`/`const` may omit the initializer (default
        // zero-fill - see sema/codegen) - useful for a fixed array local
        // that's filled in by subsequent indexed assignment. Type-inferred
        // declarations still require an initializer.
        if (accept(Tk::Assign)) {
            s->init = parse_expr();
        } else if (s->is_auto) {
            const char* kw = (t.kind==Tk::Kw_const) ? "const" : "let";
            throw ParseError(
                std::string("'") + kw + "' declaration with no type annotation requires an initializer "
                "to infer from (add ': TYPE' or an initializer)", t.line, t.col);
        }
        expect(Tk::Semicolon, "';'");
        record_local(s->name);
        return s;
    }

    // GA-LANG-07 stage 2: one pattern item: `value` or an inclusive range `lo..=hi`.
    // Each end is parsed above the `|` level, so `1 | 2` is two items, not a bit-or.
    // A pattern end may be a negative literal (`-5`): fold `-` + integer literal into one literal.
    ExprPtr parse_pat_end() {
        ExprPtr e = parse_add();
        if (auto* u = ast_as<UnaryExpr*>(e.get()); u && u->op == UnaryExpr::Op::Neg)
            if (auto* il = ast_as<IntLit*>(u->operand.get()); il && ((il->v > 0 && !il->wide) || (il->wide && il->v == INT64_MIN))) {   // (the last: -9223372036854775808)
                auto folded = std::make_unique<IntLit>(*il);
                if (il->wide) folded->wide = false; else folded->v = -il->v;
                folded->loc = e->loc;
                return folded;
            }
        return e;
    }
    void parse_pat_item(ExprPtr& lo, ExprPtr& hi) {
        lo = parse_pat_end();
        if (!at(Tk::DotDot)) return;
        const Token dd = peek();
        adv();   // '..'
        if (!(at(Tk::Assign) && peek().line == dd.line && peek().col == dd.col + 2))
            throw ParseError("a range in a pattern is inclusive on both ends: write `lo..=hi` "
                             "(for example `0..=9`)", dd.line, dd.col);
        adv();   // '='
        hi = parse_pat_end();
    }
    void parse_pat_items(ExprPtr& first, ExprPtr& first_hi, std::vector<PatAlt>& alts) {
        parse_pat_item(first, first_hi);
        while (accept(Tk::Pipe)) {
            PatAlt a;
            parse_pat_item(a.lo, a.hi);
            alts.push_back(std::move(a));
        }
    }
    // GA-LANG-16: `for (i in lo..hi) body` / `lo..=hi`, desugared here to a plain for loop
    //   { let __tc$fNh = hi; for (let mut i = lo; i < __tc$fNh; i += 1) body }
    // (the upper bound is evaluated once; a literal bound is used in place, so the loop costs exactly
    // what the C-style loop costs). Sema marks `i` read-only (LetStmt::range_var) and types an untyped
    // literal end from the other end.
    StmtPtr finish_for_range(const Token& for_tok, std::string var, ExprPtr lo) {
        const Token dd = peek();
        adv();   // '..'
        bool incl = false;
        if (at(Tk::Assign) && peek().line == dd.line && peek().col == dd.col + 2) { adv(); incl = true; }
        if (at(Tk::Dot))
            throw ParseError("a range is written with two dots: `lo..hi` (the end is left out) or `lo..=hi` (the end is included)", dd.line, dd.col);
        ExprPtr hi = parse_expr();
        if (at(Tk::DotDot))
            throw ParseError("a for range has two ends: write `for (i in lo..hi)`", peek().line, peek().col);
        expect(Tk::RParen, "')'");
        Block body;
        {
            ScopeGuard fr_scope(local_scopes_);
            record_local(var);
            body = parse_block();
        }
        const Loc fl = loc(for_tok);
        const int n = for_range_counter++;
        const std::string hname = std::string("__tc$f") + std::to_string(n) + "h";
        const bool lit_hi = ast_as<IntLit*>(hi.get()) != nullptr;
        const bool lit_lo = ast_as<IntLit*>(lo.get()) != nullptr;
        std::unique_ptr<LetStmt> hoist;
        ExprPtr bound;
        if (lit_hi) {
            bound = std::move(hi);
        } else {
            hoist = std::make_unique<LetStmt>();
            hoist->loc = hi->loc; hoist->name = hname; hoist->init = std::move(hi);
            hoist->is_auto = true; hoist->is_const = true; hoist->range_bound = true;
            bound = std::make_unique<Ident>(); bound->loc = hoist->loc;
            static_cast<Ident*>(bound.get())->name = hname;
        }
        auto init = std::make_unique<LetStmt>();
        init->loc = lo->loc; init->name = var; init->init = std::move(lo);
        init->is_auto = true; init->is_const = false; init->range_var = incl ? 2 : 1;
        if (lit_lo && hoist) init->adopt_from = hname;
        auto idv = [&]() { auto e = std::make_unique<Ident>(); e->loc = init->loc; e->name = var; return e; };
        auto cond = std::make_unique<BinExpr>();
        cond->loc = init->loc; cond->op = incl ? BinExpr::Op::Le : BinExpr::Op::Lt;
        cond->lhs = idv(); cond->rhs = std::move(bound);
        auto one = std::make_unique<IntLit>(); one->loc = init->loc; one->v = 1;
        auto step = std::make_unique<AssignExpr>();
        step->loc = init->loc; step->target = idv(); step->value = std::move(one);
        step->compound = BinExpr::Op::Add; step->tc_init_store = true;
        // `a..=m` with a variable end: m may be the largest value of the type, where `i += 1` would
        // wrap and the loop would never end. So the step records "last round" instead of counting past m:
        //   { let m = hi; let mut d = false;
        //     for (let mut i = lo; !d && i <= m; (d = (i == m)) ? i : (i += 1)) body }
        // (a literal end keeps the plain loop; sema refuses it at the type maximum).
        StmtPtr done_decl;
        ExprPtr cond_e = std::move(cond);
        ExprPtr step_e = std::move(step);
        if (incl && hoist) {
            const std::string dname = std::string("__tc$f") + std::to_string(n) + "d";
            auto dl = std::make_unique<LetStmt>();
            dl->loc = hoist->loc; dl->name = dname; dl->is_auto = true; dl->is_const = false;
            auto fl0 = std::make_unique<BoolLit>(); fl0->loc = hoist->loc; fl0->v = false;
            dl->init = std::move(fl0);
            done_decl = std::move(dl);
            auto ref = [&](const std::string& nm) { auto e = std::make_unique<Ident>(); e->loc = init->loc; e->name = nm; return e; };
            auto eq = std::make_unique<BinExpr>();
            eq->loc = init->loc; eq->op = BinExpr::Op::Eq; eq->lhs = idv(); eq->rhs = ref(hname);
            auto setd = std::make_unique<AssignExpr>();
            setd->loc = init->loc; setd->target = ref(dname); setd->value = std::move(eq);
            auto tern = std::make_unique<TernaryExpr>();
            tern->loc = init->loc; tern->cond = std::move(setd); tern->then_e = idv(); tern->else_e = std::move(step_e);
            step_e = std::move(tern);
            auto nd = std::make_unique<UnaryExpr>();
            nd->loc = init->loc; nd->op = UnaryExpr::Op::Not; nd->operand = ref(dname);
            auto both = std::make_unique<BinExpr>();
            both->loc = init->loc; both->op = BinExpr::Op::LAnd; both->lhs = std::move(nd); both->rhs = std::move(cond_e);
            cond_e = std::move(both);
        }
        auto fs = std::make_unique<ForStmt>();
        fs->loc = fl; fs->init = std::move(init); fs->cond = std::move(cond_e); fs->step = std::move(step_e);
        fs->body = std::move(body);
        if (!hoist) return fs;
        auto bs = std::make_unique<BlockStmt>();
        bs->loc = fl;
        bs->block.stmts.push_back(std::move(hoist));
        if (done_decl) bs->block.stmts.push_back(std::move(done_decl));
        bs->block.stmts.push_back(std::move(fs));
        return bs;
    }
    int for_range_counter = 0;
    static bool is_type_word(Tk k) {
        switch (k) {
        case Tk::Kw_bool: case Tk::Kw_i8: case Tk::Kw_i16: case Tk::Kw_i32: case Tk::Kw_i64: case Tk::Kw_u8: case Tk::Kw_u16: case Tk::Kw_u32: case Tk::Kw_u64:
        case Tk::Kw_f32: case Tk::Kw_f64: return true;
        default: return false;
        }
    }
    // `int n = 5;`, `float x;`, `i64 n = 5;`, `var n = 5;`, `Ship s;`: a declaration as in C or JavaScript. No statement of this language begins with
    // two names, or with a type and a name, so the message can say what to write.
    void refuse_c_declaration(const Token& t) {
        if (peek(1).kind != Tk::Ident) return;
        const Tk after = peek(2).kind;
        if (after != Tk::Assign && after != Tk::Semicolon && after != Tk::LBracket && after != Tk::Comma) return;
        if (t.kind != Tk::Ident && !is_type_word(t.kind)) return;
        std::string type = t.kind == Tk::Ident ? t.text : std::string(tok_spelling(t.kind));
        static const std::unordered_map<std::string, std::string> c_types = {
            {"int", "i64"}, {"long", "i64"}, {"short", "i16"}, {"unsigned", "u64"}, {"signed", "i64"}, {"size_t", "u64"}, {"float", "f32"}, {"double", "f64"}, {"char", "u8"}, {"byte", "u8"}, {"boolean", "bool"}};
        if (const auto it = c_types.find(type); it != c_types.end()) type = it->second;
        const std::string name = peek(1).text;
        if (type == "var" || type == "mut")
            throw ParseError("a variable that changes is declared with `let mut`: write `let mut " + name + " = ...;`", t.line, t.col);
        throw ParseError("a variable is declared with `let`, and its type comes after the name: write `let " + name + ": " + type + " = ...;` (or `let mut " + name +
                         "` when it changes)", t.line, t.col);
    }

    // Something that is no declaration stands at the top level of a file.
    [[noreturn]] void throw_top_level() {
        const Token& t = peek();
        const std::string word = t.kind == Tk::Ident ? t.text : std::string();
        const bool two_names = (t.kind == Tk::Ident || is_type_word(t.kind)) && peek(1).kind == Tk::Ident;   // `int main(`, `i64 score = 0;`
        if (word == "function" || word == "func" || word == "def" || t.kind == Tk::Kw_void || (two_names && peek(2).kind == Tk::LParen))
            throw ParseError("a function is declared with `fn`: write `fn name(a: i64) -> i64 { ... }`", t.line, t.col);
        if (word == "class" || word == "type") throw ParseError("a structure is declared with `struct`: write `struct Name { x: i64; }`", t.line, t.col);
        if (word == "var" || t.kind == Tk::Kw_let || (two_names && (peek(2).kind == Tk::Assign || peek(2).kind == Tk::Semicolon)))
            throw ParseError("a variable outside every function is declared with `global` and its type: write `global name: i64 = 0;` (or `const name: i64 = 0;` when it never changes)", t.line, t.col);
        throw ParseError("expected a declaration at top level: fn, struct, enum, global, const, namespace, import, link or static_assert"
                         " (statements go inside a function)", t.line, t.col);
    }

    StmtPtr parse_stmt() {
        DepthGuard dg(expr_depth, MAX_EXPR_DEPTH, peek());
        const Token& t = peek();
        switch (t.kind) {
        case Tk::Kw_let: case Tk::Kw_const:
            return parse_let_stmt(t);
        case Tk::Kw_auto:
            throw ParseError("'auto' declarations have been removed; use 'let x = expr;' for type inference",
                             t.line, t.col);
        case Tk::Kw_defer: { adv(); auto s=std::make_unique<DeferStmt>(); s->loc=loc(t); s->expr=parse_expr(); expect(Tk::Semicolon,"';'"); return s; }
        case Tk::Kw_delete: { adv(); auto s=std::make_unique<DeleteStmt>(); s->loc=loc(t); s->expr=parse_expr(); expect(Tk::Semicolon,"';'"); return s; }
        case Tk::Kw_static_assert: {
            auto sa = std::make_unique<StaticAssertStmt>(parse_static_assert());
            return sa;
        }
        case Tk::Kw_if: {
            // `if (c) {..} else if (c) {..} ... else {..}`. Each `else if`
            // arm becomes an IfStmt wrapped as the single statement of the
            // previous arm's else_b (the AST shape downstream passes expect),
            // but the arms are parsed ITERATIVELY so a long else-if chain does
            // not consume the parser's recursion-depth budget (it used to hit
            // the nesting limit at a few hundred arms). The arm count is
            // still capped (MAX_ELSE_IF_ARMS): sema and thin_lower follow the
            // chain iteratively, but the x86 tree-walker (codegen.cpp) still
            // recurses once per arm.
            adv();
            auto s = std::make_unique<IfStmt>();
            s->loc = loc(t);
            expect(Tk::LParen, "'('"); s->cond = parse_expr(); expect(Tk::RParen, "')'");
            s->then_b = parse_block();
            IfStmt* tail = s.get();
            size_t else_if_arms = 0;
            while (accept(Tk::Kw_else)) {
                tail->has_else = true;
                if (!at(Tk::Kw_if)) { tail->else_b = parse_block(); break; }
                const Token& it = peek();
                if (++else_if_arms > MAX_ELSE_IF_ARMS)
                    throw ParseError("too many 'else if' arms in one chain (max " +
                                     std::to_string(MAX_ELSE_IF_ARMS) + "); use a switch/match", it.line, it.col);
                adv();
                auto sub = std::make_unique<IfStmt>();
                sub->loc = loc(it);
                expect(Tk::LParen, "'('"); sub->cond = parse_expr(); expect(Tk::RParen, "')'");
                sub->then_b = parse_block();
                IfStmt* next = sub.get();
                tail->else_b.stmts.push_back(std::move(sub));
                tail = next;
            }
            return s;
        }
        case Tk::Kw_while: { adv(); auto s=std::make_unique<WhileStmt>(); s->loc=loc(t); expect(Tk::LParen,"'('"); s->cond=parse_expr(); expect(Tk::RParen,"')'"); s->body=parse_block(); return s; }
        case Tk::Kw_do: { adv(); auto s=std::make_unique<DoWhileStmt>(); s->loc=loc(t); s->body=parse_block(); expect(Tk::Kw_while,"'while'"); expect(Tk::LParen,"'('"); s->cond=parse_expr(); expect(Tk::RParen,"')'"); expect(Tk::Semicolon,"';'"); return s; }
        case Tk::Kw_for: {
            // for ( [let NAME [: TYPE] [= EXPR]] ; [COND] ; [STEP] ) { BODY }
            // — OR —
            // for ( NAME in EXPR ) { BODY }   (Tier 1 for-each over a slice)
            adv();
            if (at(Tk::Ident) && peek(1).kind == Tk::Kw_in)
                throw ParseError("the head of a `for` goes in parentheses: write `for (" + peek().text + " in 0..10) { ... }`", peek().line, peek().col);
            expect(Tk::LParen, "'('");
            if ((at(Tk::Kw_let) || at(Tk::Kw_const)) && peek(1).kind == Tk::Ident && peek(2).kind == Tk::Kw_in)
                throw ParseError("the variable of a `for ... in` loop is written without `let`: write `for (" + peek(1).text + " in ...)`", peek().line, peek().col);
            if (at(Tk::Ident) && peek(1).kind == Tk::Colon)
                throw ParseError("the variable of a `for ... in` loop takes its type from the range: write `for (" + peek().text +
                                 " in a..b)` (give one end the type you want, like `0..n`)", peek(1).line, peek(1).col);
            // Detect for-each over two names: `for (k, v in m)`, `for (i, x in xs)`
            if (at(Tk::Ident) && peek(1).kind == Tk::Comma && peek(2).kind == Tk::Ident && peek(3).kind == Tk::Kw_in) {
                auto s = std::make_unique<ForEachStmt>();
                s->loc = loc(peek());
                s->var = peek().text;
                s->var2 = peek(2).text;
                adv(); adv(); adv(); adv();   // IDENT , IDENT in
                s->iter = parse_expr();
                if (at(Tk::DotDot))
                    throw ParseError("a range has one variable: write `for (" + s->var + " in a..b)`", peek().line, peek().col);
                expect(Tk::RParen, "')'");
                {
                    ScopeGuard fe_scope(local_scopes_);
                    record_local(s->var);
                    record_local(s->var2);
                    s->body = parse_block();
                }
                return s;
            }
            // Detect for-each: IDENT 'in' ...
            if (at(Tk::Ident) && peek(1).kind == Tk::Kw_in) {
                auto s = std::make_unique<ForEachStmt>();
                s->loc = loc(peek());
                s->var = peek().text;
                adv();  // IDENT
                adv();  // 'in'
                s->iter = parse_expr();
                if (at(Tk::DotDot)) return finish_for_range(t, std::move(s->var), std::move(s->iter));
                expect(Tk::RParen, "')'");
                {
                    ScopeGuard fe_scope(local_scopes_);
                    record_local(s->var);
                    s->body = parse_block();
                }
                return s;
            }
            // C-style for
            ScopeGuard for_scope(local_scopes_);
            auto s = std::make_unique<ForStmt>();
            s->loc = loc(t);
            if (at(Tk::Kw_auto)) {
                const Token& atok = peek();
                throw ParseError("'auto' declarations have been removed; use 'let x = expr;' for type inference",
                                 atok.line, atok.col);
            }
            if (at(Tk::Kw_let) || at(Tk::Kw_const)) {
                const Token& initTok = peek();
                s->init = parse_let_stmt(initTok);   // consumes its own trailing ';'
            } else {
                expect(Tk::Semicolon, "';'");
            }
            if (!at(Tk::Semicolon)) s->cond = parse_expr();
            expect(Tk::Semicolon, "';'");
            if (!at(Tk::RParen)) s->step = parse_expr();
            expect(Tk::RParen, "')'");
            s->body = parse_block();
            return s;
        }
        case Tk::Kw_switch: {
            // switch (expr) { case LIT: stmts...  default: stmts... }
            // Sema requires each nonempty case to terminate with break/return;
            // parsing still preserves each body independently for diagnostics.
            adv();
            auto s = std::make_unique<SwitchStmt>();
            s->loc = loc(t);
            expect(Tk::LParen, "'('");
            s->subject = parse_expr();
            expect(Tk::RParen, "')'");
            expect(Tk::LBrace, "'{'");
            while (!at(Tk::RBrace) && !at(Tk::Eof)) {
                SwitchCase c;
                if (accept(Tk::Kw_default)) {
                    c.is_default = true;
                } else {
                    expect(Tk::Kw_case, "'case' or 'default'");
                    parse_pat_items(c.value, c.value_hi, c.alts);
                }
                expect(Tk::Colon, "':'");
                while (!at(Tk::Kw_case) && !at(Tk::Kw_default) && !at(Tk::RBrace) && !at(Tk::Eof)) {
                    c.body.stmts.push_back(parse_stmt());
                }
                s->cases.push_back(std::move(c));
            }
            expect(Tk::RBrace, "'}'");
            return s;
        }
        case Tk::Kw_match: {
            // match (expr) { pattern => body, ... _ => default }
            adv();
            auto s = std::make_unique<MatchStmt>();
            s->loc = loc(t);
            if (!at(Tk::LParen))
                throw ParseError("the value after `match` goes in parentheses: write `match (value) { 1 | 2 => { ... }, _ => { ... } }`", peek().line, peek().col);
            expect(Tk::LParen, "'('");
            s->subject = parse_expr();
            expect(Tk::RParen, "')'");
            expect(Tk::LBrace, "'{'");
            while (!at(Tk::RBrace) && !at(Tk::Eof)) {
                MatchArm arm;
                if (at(Tk::Ident) && peek().text == "_") {
                    arm.is_wildcard = true;
                    adv();
                } else if ((at(Tk::Ident) && (peek(1).kind == Tk::LBrace || at_qualified_brace())) ||
                           (at(Tk::DoubleColon) && peek(1).kind == Tk::Ident && peek(2).kind == Tk::LBrace) ||
                           (at(Tk::DoubleColon) && peek(1).kind == Tk::Ident && peek(2).kind == Tk::DoubleColon &&
                            peek(3).kind == Tk::Ident && peek(4).kind == Tk::LBrace)) {
                    // Tier 1 struct destructure pattern: TypeName{field, field: literal, ...}
                    // (or M::TypeName{...}, Enum::Variant{...}, or root-qualified ::TypeName{...};
                    // a pattern is followed by `=>`, so the brace lookahead is unambiguous.)
                    arm.has_struct_pat = true;
                    {
                        Loc ql = loc(peek());
                        std::string qn;
                        if (accept(Tk::DoubleColon)) {
                            qn = expect(Tk::Ident, "type name after '::'").text;
                            if (accept(Tk::DoubleColon))
                                qn += "::" + expect(Tk::Ident, "variant name after '::'").text;
                        } else {
                            qn = read_qualified_name();
                            if (qn.find("::") != std::string::npos) prog.qualified_type_refs.push_back({qn, ql});
                            else qn = qualify_type(qn);
                        }
                        arm.struct_pat.struct_name = qn;  // the type name
                    }
                    expect(Tk::LBrace, "'{' after struct pattern name");
                    while (!at(Tk::RBrace) && !at(Tk::Eof)) {
                        StructPatternField spf;
                        spf.name = expect(Tk::Ident, "field name in struct pattern").text;
                        if (accept(Tk::Colon)) {
                            spf.literal = parse_expr();  // field: literal (match value)
                        }
                        arm.struct_pat.fields.push_back(std::move(spf));
                        if (!accept(Tk::Comma)) break;
                    }
                    expect(Tk::RBrace, "'}' after struct pattern fields");
                } else {
                    parse_pat_items(arm.pattern, arm.pattern_hi, arm.alts);
                }
                // Tier 1 match guards: optional `if guard_expr` before =>
                ScopeGuard arm_scope(local_scopes_);
                if (arm.has_struct_pat) {
                    for (const auto& spf : arm.struct_pat.fields)
                        if (!spf.literal) record_local(spf.name);
                }
                if (at(Tk::Kw_if)) {
                    adv();
                    arm.guard = parse_expr();
                }
                expect(Tk::FatArrow, "'=>'");
                if (at(Tk::LBrace)) {
                    arm.body = parse_block();
                } else {
                    arm.body.stmts.push_back(parse_stmt());
                }
                s->arms.push_back(std::move(arm));
                accept(Tk::Comma);
            }
            expect(Tk::RBrace, "'}'");
            return s;
        }
        case Tk::Kw_return: { adv(); auto s=std::make_unique<ReturnStmt>(); s->loc=loc(t); if (!at(Tk::Semicolon)) s->value=parse_expr(); expect(Tk::Semicolon,"';'"); return s; }
        case Tk::Kw_break: { adv(); expect(Tk::Semicolon,"';'"); auto s=std::make_unique<BreakStmt>(); s->loc=loc(t); return s; }
        case Tk::Kw_continue: { adv(); expect(Tk::Semicolon,"';'"); auto s=std::make_unique<ContinueStmt>(); s->loc=loc(t); return s; }
        // Tier 4 / GA-LANG-15: try { ... } catch (name[: ErrKind]) { ... } ... + throw expr;
        case Tk::Kw_try: {
            adv();
            auto s = std::make_unique<TryCatchStmt>();
            s->loc = loc(t);
            s->try_body = parse_block();
            do {
                expect(Tk::Kw_catch, "'catch' after try block");
                expect(Tk::LParen, "'(' after catch");
                CatchClause cc;
                const Token& id = expect(Tk::Ident, "catch variable name");
                cc.name = id.text;
                cc.loc = loc(id);
                if (accept(Tk::Colon)) {
                    cc.type = parse_type();
                }
                expect(Tk::RParen, "')'");
                {
                    ScopeGuard catch_scope(local_scopes_);
                    record_local(cc.name);
                    cc.body = parse_block();
                }
                s->catches.push_back(std::move(cc));
            } while (at(Tk::Kw_catch));
            return s;
        }
        case Tk::Kw_throw: {
            adv();
            auto s = std::make_unique<ThrowStmt>();
            s->loc = loc(t);
            s->value = parse_expr();
            expect(Tk::Semicolon, "';'");
            return s;
        }
        case Tk::Kw_yield: {
            // #21 coroutine yield: `yield expr;` or `yield;` (void yield).
            // Sema marks the enclosing fn as a coroutine when it sees this.
            adv();
            auto s = std::make_unique<YieldStmt>();
            s->loc = loc(t);
            if (!at(Tk::Semicolon)) {
                s->value = parse_expr();
            }
            expect(Tk::Semicolon, "';'");
            return s;
        }
        case Tk::LBrace: { auto s=std::make_unique<BlockStmt>(); s->loc=loc(t); s->block=parse_block(); return s; }
        default: break;
        }
        refuse_c_declaration(t);
        // expression statement
        auto s = std::make_unique<ExprStmt>();
        s->loc = loc(t);
        s->expr = parse_expr();
        expect(Tk::Semicolon, "';'");
        return s;
    }

    Block parse_block() {
        ScopeGuard blk_scope(local_scopes_);
        Block b;
        expect(Tk::LBrace, "'{'");
        while (!at(Tk::RBrace) && !at(Tk::Eof)) {
            try { b.stmts.push_back(parse_stmt()); }
            catch (const ParseError& e) {
                errs.push_back(e.what() + std::string(" @ line ") + std::to_string(e.line));
                err_entries.push_back({e.what(), e.line, e.col});
                // Sync to the end of the broken statement: the next ';' or the '}' that closes this block, but a
                // '{ ... }' met on the way is skipped whole (its ';' and '}' are not ours), and so is an `else`
                // branch that follows it. Stopping inside it would leave the rest of the nested block, and the
                // `else` after it, to be reported as errors of their own.
                int depth = 0;
                bool at_semi = false;
                while (!at(Tk::Eof)) {
                    if (depth == 0 && at(Tk::Semicolon)) { at_semi = true; break; }
                    if (at(Tk::RBrace)) {
                        if (depth == 0) break;
                        adv();
                        if (--depth == 0 && !at(Tk::Kw_else)) break;
                        continue;
                    }
                    if (at(Tk::LBrace)) ++depth;
                    adv();
                }
                if (at_semi) accept(Tk::Semicolon);
            }
        }
        expect(Tk::RBrace, "'}'");
        return b;
    }

    void parse_program() {
        prescan_namespaces();
        while (!at(Tk::Eof)) {
            try {
                // gather annotations
                std::vector<Annotation> anns;
                while (at(Tk::At)) anns.push_back(parse_annotation());
                // F1 visibility modifier: an optional `priv` before `fn` opts a
                // function out of the module's exported surface (a bundled .em
                // name table / the JIT export table). Bare `fn` stays EXPORTED by
                // default (backward compat - existing cross-module tests/demos use
                // bare `fn` and call across modules). `priv` is only meaningful on
                // a function declaration; it is consumed here, not on let/global.
                //
                // constexpr modifier: `constexpr fn` declares a fn that CAN be
                // const-evaluated at sema time when called with all-constant
                // args (the call is rewritten to an IntLit, mirroring
                // lower_enum_access_expr). `priv` and `constexpr` may appear in
                // either order before `fn` (`priv constexpr fn` /
                // `constexpr priv fn`). Both are only valid on a fn decl.
                bool is_priv = false;
                bool is_constexpr = false;
                // accept the two modifiers in any order, at most once each
                for (int mod_pass = 0; mod_pass < 2; ++mod_pass) {
                    if (at(Tk::Kw_priv) && !is_priv) { is_priv = accept(Tk::Kw_priv); }
                    else if (at(Tk::Kw_constexpr) && !is_constexpr) { is_constexpr = accept(Tk::Kw_constexpr); }
                    else break;
                }
                if (is_priv && !at(Tk::Kw_fn)) {
                    throw ParseError("'priv' modifier is only valid on a function declaration ('priv fn')",
                                     peek().line, peek().col);
                }
                if (is_constexpr && !at(Tk::Kw_fn)) {
                    throw ParseError("'constexpr' modifier is only valid on a function declaration ('constexpr fn')",
                                     peek().line, peek().col);
                }
                if (at(Tk::Kw_fn)) {
                    prog.funcs.push_back(std::move(*parse_func(std::move(anns))));
                    prog.funcs.back().is_exported = !is_priv;
                    prog.funcs.back().is_constexpr = is_constexpr;
                } else if (at(Tk::Kw_struct)) {
                    prog.structs.push_back(std::move(*parse_struct(std::move(anns))));
                } else if (at(Tk::Kw_global) || at(Tk::Kw_const)) {
                    reject_layout_ann(anns, "globals");
                    std::vector<int64_t> grid;
                    for (const Annotation& a : anns) {
                        if (a.name != "grid") throw ParseError("annotations on globals not supported v1 (only @grid(w, h, d))", peek().line, peek().col);
                        for (const std::string& v : a.args) {
                            char* endp = nullptr;
                            const long long n = std::strtoll(v.c_str(), &endp, 10);
                            if (!endp || *endp || n < 1 || n > 65536 || grid.size() >= 3)
                                throw ParseError("@grid takes one to three sizes, each a whole number from 1 to 65536: @grid(20, 18)", peek().line, peek().col);
                            grid.push_back(n);
                        }
                        if (grid.empty()) throw ParseError("@grid takes one to three sizes: @grid(20, 18)", peek().line, peek().col);
                    }
                    bool is_const = accept(Tk::Kw_const);
                    if (!is_const) accept(Tk::Kw_global);
                    auto g = std::make_unique<GlobalDecl>();
                    g->grid = std::move(grid);
                    g->name = expect(Tk::Ident, "global name").text;
                    expect(Tk::Colon, "':'");
                    g->ty = parse_type();
                    if (accept(Tk::Assign)) g->init = parse_expr();
                    else if (is_const) throw_const_no_init(g->name);
                    fix_list_global(*g, is_const);
                    g->loc = loc(peek());
                    g->is_const = is_const;
                    expect(Tk::Semicolon, "';'");
                    record_const(*g, is_const);
                    prog.globals.push_back(std::move(*g));
                } else if (at(Tk::Kw_link)) {
                    reject_layout_ann(anns, "link");
                    if (!anns.empty()) throw ParseError("annotations on link not supported", peek().line, peek().col);
                    prog.links.push_back(std::move(*parse_link()));
                } else if (at(Tk::Kw_enum)) {
                    reject_layout_ann(anns, "enums");
                    if (!anns.empty()) throw ParseError("annotations on enums not supported v1", peek().line, peek().col);
                    prog.enums.push_back(std::move(*parse_enum()));
                } else if (at(Tk::Kw_static_assert)) {
                    reject_layout_ann(anns, "static_assert");
                    if (!anns.empty()) throw ParseError("annotations on static_assert not supported v1", peek().line, peek().col);
                    prog.static_asserts.push_back(parse_static_assert());
                } else if (at(Tk::Kw_namespace)) {
                    reject_layout_ann(anns, "namespace");
                    if (!anns.empty()) throw ParseError("annotations on namespace not supported", peek().line, peek().col);
                    parse_namespace();
                } else if (at(Tk::Semicolon)) {
                    adv(); // empty top-level stmt
                } else if (!errs.empty()) {
                    adv();   // after a first error the rest of a broken body lands here: no message per leftover token
                } else {
                    throw_top_level();
                }
            } catch (const ParseError& e) {
                errs.push_back(std::string(e.what()) + " @ line " + std::to_string(e.line));
                err_entries.push_back({e.what(), e.line, e.col});
                // sync: skip to next ';' or '}', consuming it; guarantee progress
                // so a stray '}' (from a body we synced into) can't stall the loop.
                while (!at(Tk::Semicolon) && !at(Tk::RBrace) && !at(Tk::Eof)) adv();
                if (at(Tk::Semicolon) || at(Tk::RBrace)) adv();
                else if (!at(Tk::Eof)) adv();
            }
        }
        for (const ShadowRef& sr : *shadow_refs_)
            if (const_sizes_->count(sr.key)) {
                const std::string m = "array size '" + sr.name + "' is used before 'const " + sr.name +
                    "' is declared in this namespace (a size name must be declared earlier; it would otherwise "
                    "silently bind to the outer '" + sr.name + "')";
                errs.push_back(m + " @ line " + std::to_string(sr.line));
                err_entries.push_back({m, sr.line, sr.col});
            }
        // GA-LANG-14: synthesized backing structs of every bounded-list type spelled above.
        for (auto& sd : *tc_structs_) prog.structs.push_back(std::move(sd));
        tc_structs_->clear();
    }
};

} // namespace

ParseResult parse(std::vector<Token> toks) {
    P p; p.toks = std::move(toks);
    try { p.parse_program(); }
    catch (const ParseError& e) {
        p.errs.push_back(std::string(e.what()) + " @ line " + std::to_string(e.line));
        p.err_entries.push_back({e.what(), e.line, e.col});
    }
    ParseResult r;
    r.program = std::move(p.prog);
    if (!p.errs.empty()) {
        r.ok = false;
        std::ostringstream os; for (auto& e : p.errs) os << e << "\n";
        r.error = os.str();
        r.errors = std::move(p.err_entries);
        r.err_line = r.errors.front().line;
        r.err_col = r.errors.front().col;
    }
    return r;
}

} // namespace ember
