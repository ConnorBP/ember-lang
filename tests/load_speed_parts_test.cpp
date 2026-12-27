// load_speed_parts_test - the small parts a load was made faster with, each against a plain model of what it must do.
//
//   1. Binary operators: the parser's one loop over binding levels against a model written from the language's table: every pair and every
//      triple of the 18 operators, printed with all brackets. Control: a table with two levels swapped does not agree.
//   2. Words: every keyword is found, whatever stands near one (a letter more, one less, another case) is a name.
//   3. PtrVec against std::vector: the same random calls on both; RareString against std::string.
//   4. Tokens: a source with more tokens than the lexer makes room for; literal values in the shared member.
//   5. finalize_image: several functions in one mapping run, each finds its own read-only data, a function with an unbound native is refused by
//      its index and nothing stays registered.
#include "../src/ast.hpp"
#include "../src/ast_cast.hpp"
#include "../src/engine.hpp"
#include "../src/lexer.hpp"
#include "../src/parser.hpp"
#include "../src/thin_vec.hpp"
#include "../src/trap_locs.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <random>
#include <string>
#include <utility>
#include <vector>

using namespace ember;

static int g_fail = 0, g_pass = 0;
static void check(bool ok, const std::string& what) {
    if (ok) { ++g_pass; return; }
    ++g_fail;
    std::fprintf(stderr, "FAIL: %s\n", what.c_str());
}

// ---- 1 ----
struct Op { const char* text; int level; BinExpr::Op op; };
static const Op kOps[] = {
    {"||", 1, BinExpr::Op::LOr}, {"&&", 2, BinExpr::Op::LAnd}, {"^", 3, BinExpr::Op::Xor}, {"|", 4, BinExpr::Op::Or}, {"&", 5, BinExpr::Op::And},
    {"==", 6, BinExpr::Op::Eq}, {"!=", 6, BinExpr::Op::Neq}, {"<", 7, BinExpr::Op::Lt}, {"<=", 7, BinExpr::Op::Le}, {">", 7, BinExpr::Op::Gt},
    {">=", 7, BinExpr::Op::Ge}, {"<<", 8, BinExpr::Op::Shl}, {">>", 8, BinExpr::Op::Shr}, {"+", 9, BinExpr::Op::Add}, {"-", 9, BinExpr::Op::Sub},
    {"*", 10, BinExpr::Op::Mul}, {"/", 10, BinExpr::Op::Div}, {"%", 10, BinExpr::Op::Mod}};
static const char* text_of(BinExpr::Op op) {
    for (const Op& o : kOps) if (o.op == op) return o.text;
    return "?";
}
static std::string shown(const Expr& e) {
    if (auto* b = ast_as<const BinExpr*>(&e)) return "(" + shown(*b->lhs) + text_of(b->op) + shown(*b->rhs) + ")";
    if (auto* i = ast_as<const Ident*>(&e)) return i->name;
    return "?";
}
// The model: the operator that binds least, the last of its level, is the root (left-associative).
static std::string model(const std::vector<std::string>& names, const std::vector<int>& ops, size_t lo, size_t hi, const int* level) {
    if (lo == hi) return names[lo];
    size_t at = lo;
    for (size_t k = lo; k < hi; ++k) if (level[ops[k]] <= level[ops[at]]) at = k;
    return "(" + model(names, ops, lo, at, level) + kOps[ops[at]].text + model(names, ops, at + 1, hi, level) + ")";
}
static std::string parsed(const std::string& expr) {
    LexResult lr = tokenize("fn f() { x = " + expr + "; }");
    if (!lr.ok) return "lex: " + lr.error;
    ParseResult pr = parse(std::move(lr.toks));
    if (!pr.ok) return "parse: " + pr.error;
    auto* es = ast_as<ExprStmt*>(pr.program.funcs.at(0).body.stmts.at(0).get());
    auto* as = es ? ast_as<AssignExpr*>(es->expr.get()) : nullptr;
    return as ? shown(*as->value) : "?";
}
static void operators() {
    const int n = int(sizeof kOps / sizeof kOps[0]);
    int level[sizeof kOps / sizeof kOps[0]], wrong[sizeof kOps / sizeof kOps[0]];
    for (int i = 0; i < n; ++i) { level[i] = kOps[i].level; wrong[i] = level[i] == 9 ? 10 : level[i] == 10 ? 9 : level[i]; }
    const std::vector<std::string> names = {"a", "b", "c", "d"};
    int bad = 0, wrong_differs = 0;
    std::string first;
    for (int i = 0; i < n; ++i)
        for (int j = 0; j < n; ++j)
            for (int k = -1; k < n; ++k) {
                std::vector<int> ops = {i, j};
                std::string src = std::string("a ") + kOps[i].text + " b " + kOps[j].text + " c";
                if (k >= 0) { ops.push_back(k); src += std::string(" ") + kOps[k].text + " d"; }
                const std::string got = parsed(src), want = model(names, ops, 0, ops.size(), level);
                if (got != want && !bad++) first = src + ": got " + got + ", want " + want;
                wrong_differs += got != model(names, ops, 0, ops.size(), wrong);
            }
    check(bad == 0, "every pair and triple of operators binds as the table says (" + std::to_string(bad) + " do not; " + first + ")");
    check(wrong_differs > 100, "a table with + and * swapped does not agree (control)");
}

// ---- 2 ----
static void words() {
    const char* const kw[] = {"fn", "struct", "global", "let", "mut", "const", "constexpr", "defer", "priv", "static_assert", "namespace", "if", "else", "while", "do", "for",
        "switch", "case", "default", "break", "continue", "return", "as", "auto", "in", "try", "catch", "throw", "yield", "sizeof", "offsetof", "link", "enum", "match", "new",
        "delete", "null", "bool", "i8", "i16", "i32", "i64", "u8", "u16", "u32", "u64", "f32", "f64", "void"};
    auto kind = [](const std::string& w) { LexResult r = tokenize(w); return r.ok && r.toks.size() == 2 && r.toks[0].text == w ? r.toks[0].kind : Tk::Eof; };
    std::vector<Tk> seen;
    for (const char* w : kw) {
        const std::string s = w;
        const Tk k = kind(s);
        check(k != Tk::Ident && k != Tk::Eof, "`" + s + "` is a keyword");
        for (Tk o : seen) check(o != k, "`" + s + "` has a kind of its own");
        seen.push_back(k);
        check(kind(s + "_") == Tk::Ident && kind(s + "9") == Tk::Ident && kind("_" + s) == Tk::Ident, "a word that starts or ends like `" + s + "` is a name");
        std::string up = s;
        up[0] = char(up[0] - 'a' + 'A');
        check(kind(up) == Tk::Ident, "`" + up + "` is a name");
    }
    check(tokenize("true").toks[0].kind == Tk::BoolLit && tokenize("true").toks[0].bvalue && tokenize("false").toks[0].kind == Tk::BoolLit && !tokenize("false").toks[0].bvalue,
          "true and false are values");
    check(kind(std::string(40, 'a')) == Tk::Ident && kind(std::string(5000, 'n')) == Tk::Ident, "long names");
}

// ---- 3 ----
static void vectors() {
    std::mt19937 rng(7);
    for (int round = 0; round < 200; ++round) {
        PtrVec<int32_t> a;
        std::vector<int32_t> b;
        bool same = true;
        for (int step = 0; step < 60 && same; ++step) {
            const int32_t v = int32_t(rng());
            switch (rng() % 10) {
            case 0: case 1: case 2: a.push_back(v); b.push_back(v); break;
            case 3: if (!b.empty()) { a.push_back(a[0]); b.push_back(b[0]); } break;   // one of its own, also when it has to grow
            case 4: if (!b.empty()) { a.pop_back(); b.pop_back(); } break;
            case 5: { const size_t i = rng() % (b.size() + 1); a.insert(a.begin() + i, v); b.insert(b.begin() + long(i), v); break; }
            case 6: if (!b.empty()) { const size_t i = rng() % b.size(); a.erase(a.begin() + i); b.erase(b.begin() + long(i)); } break;
            case 7: { const size_t n = rng() % 20; a.resize(n, v); b.resize(n, v); break; }
            case 8: { PtrVec<int32_t> c = a, d; d = c; a = std::move(d); break; }
            default: if (rng() % 8 == 0) { a.clear(); b.clear(); } else { const std::vector<int32_t> x = {v, 1, 2}; const size_t i = rng() % (b.size() + 1); a.insert(a.begin() + i, x.begin(), x.end()); b.insert(b.begin() + long(i), x.begin(), x.end()); }
            }
            same = a.size() == b.size() && a.empty() == b.empty() && std::vector<int32_t>(a) == b && (b.empty() || (a.back() == b.back() && a.front() == b.front()));
        }
        check(same, "PtrVec holds what std::vector holds (round " + std::to_string(round) + ")");
    }
    PtrVec<uint32_t> e;
    check(sizeof e == sizeof(void*) && e.data() == nullptr && e.begin() == e.end(), "an empty PtrVec is a null pointer");
    e = {1, 2, 3};
    PtrVec<uint32_t> m = std::move(e);
    check(m.size() == 3 && m == PtrVec<uint32_t>{1, 2, 3} && m != PtrVec<uint32_t>{1, 2}, "a list, a move, a compare");

    RareString s, t;
    check(sizeof s == sizeof(void*) && s.empty() && s.str().empty() && s == "" && s == t, "an empty RareString");
    s = "abc";
    t = s;
    s = std::string("d");
    check(t == "abc" && s == "d" && "x" + t + "y" == "xabcy" && t != s && t.size() == 3, "RareString copies and joins");
    s = "";
    check(s.empty() && std::string("q") + s == "q", "and is empty again");
}

// ---- 4 ----
static void tokens() {
    std::string dense;
    for (int i = 0; i < 20000; ++i) dense += "(-";   // two bytes, two tokens: far more than room was made for
    const LexResult r = tokenize(dense);
    bool ok = r.ok && r.toks.size() == 40001;
    for (size_t i = 0; ok && i < 40000; ++i) ok = r.toks[i].kind == (i % 2 ? Tk::Minus : Tk::LParen) && r.toks[i].line == 1 && r.toks[i].col == i + 1;
    check(ok && r.toks.back().kind == Tk::Eof, "a text of nothing but operators");
    const LexResult v = tokenize("18446744073709551615 7 1.5 2f 'A' 0xFF");
    check(v.ok && v.toks.size() == 7 && v.toks[0].wide && uint64_t(v.toks[0].ivalue) == UINT64_MAX && v.toks[1].ivalue == 7 && !v.toks[1].wide && v.toks[2].kind == Tk::FloatLit &&
              v.toks[2].fvalue == 1.5 && !v.toks[2].f32_suffix && v.toks[3].fvalue == 2.0 && v.toks[3].f32_suffix && v.toks[4].is_char && v.toks[4].ivalue == 65 && v.toks[5].ivalue == 255,
          "whole numbers and floats in the shared member");
}

// ---- 5 ----
#if defined(__x86_64__) || defined(_M_X64) || defined(__aarch64__)
static CompiledFn returns(int64_t v) {   // fn() -> v (v below 65536)
    CompiledFn f;
    f.name = "r" + std::to_string(v);
#if defined(__aarch64__)
    const uint32_t ins[] = {0xD2800000u | uint32_t(v) << 5, 0xD65F03C0u};   // movz x0, #v ; ret
    f.bytes.resize(sizeof ins);
    std::memcpy(f.bytes.data(), ins, sizeof ins);
#else
    f.bytes = {0x48, 0xB8, uint8_t(v), uint8_t(v >> 8), 0, 0, 0, 0, 0, 0, 0xC3};   // mov rax, v ; ret
#endif
    return f;
}
static CompiledFn returns_data(const std::string& text, uint32_t addend) {   // fn() -> the address of its read-only data + addend
    CompiledFn f = returns(0);
    f.name = "d_" + text;
#if defined(__aarch64__)
    const uint32_t ins[] = {0x58000040u, 0xD65F03C0u, 0, 0};   // ldr x0, the 8 bytes behind the ret
    f.bytes.resize(sizeof ins);
    std::memcpy(f.bytes.data(), ins, sizeof ins);
    const uint32_t at = 8;
#else
    const uint32_t at = 2;
#endif
    f.rodata.assign(text.begin(), text.end());
    f.abs_fixups.push_back({at, AbsFixup::FunctionRodataBase, addend});
    return f;
}
static int64_t run(const CompiledFn& f) { return reinterpret_cast<int64_t (*)()>(f.entry)(); }

static void image() {
    const size_t before = debug_locs_count();
    std::vector<CompiledFn> fns;
    for (int i = 0; i < 300; ++i) fns.push_back(i % 3 == 2 ? returns_data("text number " + std::to_string(i), uint32_t(i % 5)) : returns(i));
    auto locs = std::make_shared<FnDebugLocs>();
    locs->fn = "seven";
    locs->note(0, 11, 3);
    fns[7].debug_locs = locs;
    size_t bad = 0;
    void* img = finalize_image(fns, &bad);
    check(img != nullptr, "300 functions are mapped");
    if (!img) return;
    bool ok = true;
    for (int i = 0; i < 300; ++i) {
        const std::string want = "text number " + std::to_string(i);
        if (i % 3 == 2) ok = ok && std::memcmp(reinterpret_cast<const char*>(run(fns[size_t(i)])), want.data() + i % 5, want.size() - size_t(i % 5)) == 0;
        else ok = ok && run(fns[size_t(i)]) == i;
        ok = ok && fns[size_t(i)].exec == nullptr && reinterpret_cast<uintptr_t>(fns[size_t(i)].entry) % 64 == 0;
        if (i) ok = ok && static_cast<char*>(fns[size_t(i)].entry) >= static_cast<char*>(fns[size_t(i - 1)].entry) + fns[size_t(i - 1)].bytes.size() + fns[size_t(i - 1)].rodata.size();
    }
    check(ok, "each one gives its own number or its own data, none lies in another");
    uint32_t off = 99;
    check(debug_locs_count() == before + 1 && debug_locs_find(fns[7].entry, &off) == locs && off == 0 && !debug_locs_find(fns[8].entry, &off), "the trap table is registered for its function alone");
    free_image(img, fns);
    check(debug_locs_count() == before, "and taken away with the image");

    std::vector<CompiledFn> no;
    for (int i = 0; i < 5; ++i) no.push_back(returns(i));
    no[3].bytes.resize(24, 0);
    no[3].native_fixups.push_back({16, "nobody", Type{}, {}});   // the cell holds 0: a call of address 0
    no[1].debug_locs = locs;
    bad = 99;
    check(finalize_image(no, &bad) == nullptr && bad == 3 && debug_locs_count() == before, "a function with an unbound native is refused by its index, nothing is mapped or registered");
    std::vector<CompiledFn> none;
    check(finalize_image(none, &bad) == nullptr, "no functions, no image");
}
#else
static void image() {}
#endif

int main() {
    operators();
    words();
    vectors();
    tokens();
    image();
    std::printf("load_speed_parts_test: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
