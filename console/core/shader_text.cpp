// shader_text.cpp - see shader_text.hpp.
#include "shader_text.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ember::console {
namespace {

enum class Tk : uint8_t { Word, Num, Op, Line };   // Line: a whole preprocessor line
struct Tok {
    uint32_t at = 0, len = 0;
    Tk kind = Tk::Op;
};

bool word_char(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'; }
bool digit(char c) { return c >= '0' && c <= '9'; }
bool one_mark(char a, char b) { return a != '\0' && std::strchr("+-*/%<>=!&|^", a) && ((a == b && a != '*' && a != '%' && a != '!') || b == '=' || (a == '/' && b == '*')); }   // the two would read as one mark (`- -1`), or as a note

std::vector<Tok> tokens(const std::string& g) {
    std::vector<Tok> out;
    out.reserve(g.size() / 3);
    const size_t n = g.size();
    for (size_t i = 0; i < n;) {
        const char c = g[i];
        if (c == ' ' || c == '\n' || c == '\t' || c == '\r') { ++i; continue; }
        if (c == '/' && i + 1 < n && g[i + 1] == '/') { i = std::min(g.find('\n', i), n); continue; }
        size_t e = i + 1;
        Tk k = Tk::Op;
        if (c == '#') {
            e = std::min(g.find('\n', i), n);
            k = Tk::Line;
        } else if (digit(c) || (c == '.' && i + 1 < n && digit(g[i + 1]))) {
            while (e < n && (word_char(g[e]) || g[e] == '.' || ((g[e] == '+' || g[e] == '-') && (g[e - 1] == 'e' || g[e - 1] == 'E') && !(g[i] == '0' && (g[i + 1] == 'x' || g[i + 1] == 'X'))))) ++e;
            k = Tk::Num;
        } else if (word_char(c)) {
            while (e < n && word_char(g[e])) ++e;
            k = Tk::Word;
        } else {
            for (const char* op : {"<<=", ">>=", "<<", ">>", "<=", ">=", "==", "!=", "&&", "||", "^^", "++", "--", "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^="})
                if (g.compare(i, std::strlen(op), op) == 0) { e = i + std::strlen(op); break; }
        }
        out.push_back({uint32_t(i), uint32_t(e - i), k});
        i = e;
    }
    return out;
}

// One thing at the top level of the text: tokens first .. last.
struct Item {
    enum Kind : uint8_t { Fixed, Define, Func, Decl } kind = Fixed;   // Fixed: #version, precision, layout, uniforms: always there. Decl: a global, a struct
    uint32_t first = 0, last = 0;
    std::string_view name;   // of a Define or a Func
};

struct Parsed {
    const std::string& g;
    std::vector<Tok> t;
    std::vector<Item> items;
    bool whole = true;   // false: a shape this file does not know (the text then stays as it is)
    std::string_view word(size_t i) const { return std::string_view(g).substr(t[i].at, t[i].len); }
    bool is(size_t i, const char* s) const { return i < t.size() && word(i) == s; }

    explicit Parsed(const std::string& text) : g(text), t(tokens(text)) {
        for (size_t i = 0; i < t.size();) {
            Item it;
            it.first = uint32_t(i);
            if (t[i].kind == Tk::Line) {
                const std::string_view l = word(i);
                if (l.rfind("#define ", 0) == 0) {
                    size_t b = 8, e = b;
                    while (e < l.size() && word_char(l[e])) ++e;
                    it.kind = Item::Define;
                    it.name = l.substr(b, e - b);
                } else if (l.rfind("#version", 0) != 0 && l.rfind("#extension", 0) != 0) {
                    whole = false;   // #if, #line and the rest
                    return;
                }
                it.last = uint32_t(i++);
                items.push_back(it);
                continue;
            }
            int depth = 0;
            size_t j = i, paren = 0;
            bool body = false;
            const bool is_struct = is(i, "struct");
            for (; j < t.size(); ++j) {
                if (t[j].kind == Tk::Line) { whole = false; return; }
                if (t[j].kind != Tk::Op || t[j].len != 1) continue;
                const char c = g[t[j].at];
                if (c == '(' || c == '{' || c == '[') {
                    if (c == '(' && depth == 0 && paren == 0) paren = j;
                    ++depth;
                } else if (c == ')' || c == '}' || c == ']') {
                    if (--depth < 0) { whole = false; return; }
                    if (depth == 0 && c == '}' && !is_struct) { body = true; break; }
                } else if (c == ';' && depth == 0) break;
            }
            if (j >= t.size()) { whole = false; return; }
            it.last = uint32_t(j);
            if (is_struct && !is(j - 1, "}")) { whole = false; return; }   // `struct S { ... } v;`: nobody writes it
            if (is(i, "precision") || is(i, "layout") || is(i, "in") || is(i, "out") || is(i, "uniform")) it.kind = Item::Fixed;
            else if (body) {
                if (paren == 0 || t[paren - 1].kind != Tk::Word) { whole = false; return; }
                it.kind = Item::Func;
                it.name = word(paren - 1);
            } else it.kind = Item::Decl;
            items.push_back(it);
            i = j + 1;
        }
    }
};

// How tightly an operator binds: 1 a name, a number, a call, `.x`, `[i]`; 2 a sign; 3 .. 13 the operators of two sides; 14 `? :`; 15 `=`; 16 the comma.
int binds(std::string_view o) {
    if (o.size() == 1) switch (o[0]) {
        case '*': case '/': case '%': return 3;
        case '+': case '-': return 4;
        case '<': case '>': return 6;
        case '&': return 8;
        case '^': return 9;
        case '|': return 10;
        case '?': case ':': return 14;
        case '=': return 15;
        case ',': return 16;
        default: return 0;
    }
    if (o == "<<" || o == ">>") return 5;
    if (o == "<=" || o == ">=") return 6;
    if (o == "==" || o == "!=") return 7;
    if (o == "&&") return 11;
    if (o == "^^") return 12;
    if (o == "||") return 13;
    if (o == "++" || o == "--") return 2;
    return 15;   // += and its like
}

// Marks the brackets among the tokens first .. last that the tree does not need. `(a * b) + c`, `(a - b) - c` and `f((x))` do without; `a - (b - c)` and
// `(a + b) * c` do not: sums of floats keep their order exactly.
void spare_brackets(const Parsed& p, size_t first, size_t last, std::vector<bool>& drop) {
    struct Open { size_t at; int loosest; };
    std::vector<Open> open;
    auto is_op = [&](size_t i) { return p.t[i].kind == Tk::Op; };
    auto chr = [&](size_t i) { return is_op(i) && p.t[i].len == 1 ? p.g[p.t[i].at] : '\0'; };
    // an operator with nothing to its left that could be an operand is a sign
    auto sign = [&](size_t i) {
        if (i == first) return true;
        if (!is_op(i - 1)) return p.is(i - 1, "return");
        const char c = chr(i - 1);
        return c != ')' && c != ']' && !p.is(i - 1, "++") && !p.is(i - 1, "--");
    };
    for (size_t i = first; i <= last; ++i) {
        const char c = chr(i);
        if (c == '(' || c == '[' || c == '{') { open.push_back({i, 1}); continue; }
        if (c == ')' || c == ']' || c == '}') {
            if (open.empty()) return;
            const Open o = open.back();
            open.pop_back();
            if (c != ')' || o.at == first || i == last || i == o.at + 1 || o.loosest >= 16) continue;
            const size_t l = o.at - 1, r = i + 1;
            bool can = false;
            if (!is_op(l)) can = p.is(l, "return");
            else if (const char lc = chr(l); lc == '(' || lc == '[' || lc == ',' || lc == '?') can = true;
            else if (lc == ';') can = chr(r) == ';';
            else if (lc == ':') can = o.loosest <= 14;
            else if (lc == ')' || lc == ']' || lc == '{' || lc == '}' || lc == '.') can = false;
            else if (lc == '!' || lc == '~' || p.is(l, "++") || p.is(l, "--") || ((lc == '-' || lc == '+') && sign(l))) can = o.loosest == 1;
            else { const int b = binds(p.word(l)); can = b == 15 || (b != 0 && o.loosest < b); }
            if (can) {
                const char rc = chr(r);
                if (!is_op(r)) can = false;
                else if (rc == ')' || rc == ']' || rc == ',' || rc == ';') can = true;
                else if (rc == '.' || rc == '[' || rc == '(' || p.is(r, "++") || p.is(r, "--")) can = o.loosest == 1 && p.t[o.at + 1].kind != Tk::Num;
                else if (rc == '?') can = o.loosest < 14;
                else if (rc == ':') can = o.loosest <= 14;
                else { const int b = binds(p.word(r)); can = b != 0 && b < 14 && o.loosest <= b; }
            }
            if (can) {
                drop[o.at] = drop[i] = true;
                if (!open.empty()) open.back().loosest = std::max(open.back().loosest, o.loosest);   // what stood in them now stands beside what is around them
            }
            continue;
        }
        if (open.empty() || !is_op(i) || c == '.') continue;
        int b = c == '!' || c == '~' || ((c == '-' || c == '+') && sign(i)) ? 2 : binds(p.word(i));
        if (c == ';') b = 16;
        open.back().loosest = std::max(open.back().loosest, b == 0 ? 16 : b);
    }
}

}  // namespace

GlslText& glsl_text_kind() {
    static GlslText k = [] {
        if (std::getenv("EMBER_GLSL_LINES")) return GlslText::Long;
        const char* e = std::getenv("EMBER_GLSL_TEXT");
        if (!e) return GlslText::Short;
        return !std::strcmp(e, "long") ? GlslText::Long : !std::strcmp(e, "reached") ? GlslText::Reached : GlslText::Short;
    }();
    return k;
}

void glsl_drop_unreached(std::string& g) {
    const Parsed p(g);
    if (!p.whole) return;
    const size_t n = p.items.size();
    std::unordered_multimap<std::string_view, size_t> by_name;   // what a word may stand for
    std::vector<size_t> work;
    std::vector<bool> keep(n, false);
    for (size_t k = 0; k < n; ++k) {
        const Item& it = p.items[k];
        if (it.kind == Item::Fixed || (it.kind == Item::Func && it.name == "main")) { keep[k] = true; work.push_back(k); }
        else if (it.kind != Item::Decl) by_name.emplace(it.name, k);
        else {   // the names of `vec3 c = vec3(0.0), d;`: a word before one of , ; = [ . A word of a start value may be taken for one: then the line stays, no harm. Of a struct its own name
            const bool st = p.is(it.first, "struct");
            if (st) by_name.emplace(p.word(it.first + 1), k);
            for (size_t i = it.first; i < it.last && !st; ++i)
                if (p.t[i].kind == Tk::Word && (p.is(i + 1, ",") || p.is(i + 1, ";") || p.is(i + 1, "=") || p.is(i + 1, "["))) by_name.emplace(p.word(i), k);
        }
    }
    auto named = [&](std::string_view w) {
        const auto r = by_name.equal_range(w);
        for (auto it = r.first; it != r.second; ++it)
            if (!keep[it->second]) { keep[it->second] = true; work.push_back(it->second); }
    };
    while (!work.empty()) {
        const Item& it = p.items[work.back()];
        work.pop_back();
        if (it.kind == Item::Define) {
            const std::string_view l = p.word(it.first);
            for (size_t i = 8 + it.name.size(); i < l.size();) {
                size_t e = i;
                while (e < l.size() && word_char(l[e])) ++e;
                if (e > i) named(l.substr(i, e - i));
                i = std::max(e, i + 1);
            }
            continue;
        }
        for (size_t i = it.first; i <= it.last; ++i)
            if (p.t[i].kind == Tk::Word && !(i > it.first && p.is(i - 1, "."))) named(p.word(i));
    }
    std::string out;
    out.reserve(g.size());
    for (size_t k = 0; k < n; ++k) {
        if (!keep[k]) continue;
        const size_t from = p.t[p.items[k].first].at, to = k + 1 < n ? p.t[p.items[k + 1].first].at : g.size();
        out.append(g, from, to - from);
        if (out.back() != '\n' && k + 1 < n && !keep[k + 1]) out += '\n';
    }
    g = std::move(out);
}

std::string glsl_reached(std::string g) {
    if (glsl_text_kind() != GlslText::Long) glsl_drop_unreached(g);
    return g;
}

void glsl_tighten(std::string& g) {
    const Parsed p(g);
    if (!p.whole) return;
    std::string out;
    out.reserve(g.size());
    std::vector<bool> drop(p.t.size(), false);
    for (const Item& it : p.items) {
        const size_t from = p.t[it.first].at, to = size_t(p.t[it.last].at) + p.t[it.last].len;
        if (it.kind == Item::Fixed || it.kind == Item::Define || (it.kind == Item::Func && (it.name == "main" || it.name == "e_pget"))) {
            out.append(g, from, to - from);
            out += '\n';
            continue;
        }
        spare_brackets(p, it.first, it.last, drop);
        const Tok* before = nullptr;
        for (size_t i = it.first; i <= it.last; ++i) {
            if (drop[i]) continue;
            const Tok& k = p.t[i];
            if (before && before->at + before->len != k.at) {   // two words, or two operators that would read as one, need what stood between them
                const char a = g[before->at + before->len - 1], b = g[k.at];
                if ((word_char(a) && word_char(b)) || one_mark(a, b) || (before->kind == Tk::Num && b == '.')) out += ' ';
            }
            out.append(g, k.at, k.len);
            before = &k;
        }
        out += '\n';
    }
    g = std::move(out);
}

}  // namespace ember::console
