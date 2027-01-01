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
    char one = '\0';      // an Op of one letter: the letter
    uint8_t binds = 0;    // an Op: see op_binds
};

struct WordChars {
    bool is[256] = {};
    constexpr WordChars() { for (int c = 0; c < 256; ++c) is[c] = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'; }
};
constexpr WordChars kWord;
bool word_char(char c) { return kWord.is[uint8_t(c)]; }
bool digit(char c) { return c >= '0' && c <= '9'; }
bool mark_char(char c) {
    switch (c) { case '+': case '-': case '*': case '/': case '%': case '<': case '>': case '=': case '!': case '&': case '|': case '^': return true; default: return false; }
}
// the two would read as one mark (`- -1`), or as a note
bool one_mark(char a, char b) { return mark_char(a) && ((a == b && a != '*' && a != '%' && a != '!') || b == '=' || (a == '/' && b == '*')); }

// How tightly an operator binds: 1 a name, a number, a call, `.x`, `[i]`; 2 a sign, `++`; 3 .. 13 the operators of two sides; 14 `? :`; 15 `=`; 16 the comma; 0 none.
int op_binds(const char* o, size_t n) {
    const char a = o[0], b = n > 1 ? o[1] : '\0';
    if (n == 1) switch (a) {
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
    if (n == 2 && a == b) switch (a) {
        case '<': case '>': return 5;
        case '=': return 7;
        case '&': return 11;
        case '^': return 12;
        case '|': return 13;
        default: return 2;   // ++ --
    }
    if (n == 2 && (a == '<' || a == '>')) return 6;
    if (n == 2 && a == '!') return 7;
    return 15;   // += and its like
}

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
        } else if (e < n && mark_char(c)) {
            if (g[e] == c && c != '*' && c != '/' && c != '%' && c != '!') { ++e; if ((c == '<' || c == '>') && e < n && g[e] == '=') ++e; }
            else if (g[e] == '=') ++e;
        }
        out.push_back({uint32_t(i), uint32_t(e - i), k, k == Tk::Op && e == i + 1 ? c : '\0', uint8_t(k == Tk::Op ? op_binds(&g[i], e - i) : 0)});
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
    bool is(size_t i, std::string_view s) const { return i < t.size() && t[i].len == s.size() && word(i) == s; }
    char one(size_t i) const { return i < t.size() ? t[i].one : '\0'; }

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
                const char c = t[j].one;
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

// Marks the brackets among the tokens first .. last that the tree does not need. `(a * b) + c`, `(a - b) - c` and `f((x))` do without; `a - (b - c)` and
// `(a + b) * c` do not: sums of floats keep their order exactly.
void spare_brackets(const Parsed& p, size_t first, size_t last, std::vector<bool>& drop) {
    struct Open { size_t at; int loosest; };   // the loosest operator that stands in them, not deeper
    std::vector<Open> open;
    const std::vector<Tok>& t = p.t;
    // `-` or `+` with nothing to its left that could be an operand is a sign
    auto sign = [&](size_t i) {
        if (i == first) return true;
        const Tok& b = t[i - 1];
        if (b.kind != Tk::Op) return p.is(i - 1, "return");
        return b.one != ')' && b.one != ']' && !(b.one == '\0' && b.binds == 2);
    };
    for (size_t i = first; i <= last; ++i) {
        if (t[i].kind != Tk::Op) continue;
        const char c = t[i].one;
        if (c == '(' || c == '[' || c == '{') { open.push_back({i, 1}); continue; }
        if (c == ')' || c == ']' || c == '}') {
            if (open.empty()) return;
            const Open o = open.back();
            open.pop_back();
            if (c != ')' || o.at == first || i == last || i == o.at + 1 || o.loosest >= 16) continue;
            const Tok &l = t[o.at - 1], &r = t[i + 1];
            bool can = false;
            if (l.kind != Tk::Op) can = p.is(o.at - 1, "return");
            else if (l.one == '(' || l.one == '[' || l.one == ',' || l.one == '?') can = true;
            else if (l.one == ';') can = r.one == ';';
            else if (l.one == ':') can = o.loosest <= 14;
            else if (l.one == '!' || l.one == '~' || (l.one == '\0' && l.binds == 2) || ((l.one == '-' || l.one == '+') && sign(o.at - 1))) can = o.loosest == 1;
            else can = l.binds == 15 || (l.binds != 0 && o.loosest < l.binds);   // (0: `)`, `{`, `.` and the like)
            if (can) {
                if (r.kind != Tk::Op) can = false;
                else if (r.one == ')' || r.one == ']' || r.one == ',' || r.one == ';') can = true;
                else if (r.one == '.' || r.one == '[' || r.one == '(' || (r.one == '\0' && r.binds == 2)) can = o.loosest == 1 && t[o.at + 1].kind != Tk::Num;
                else if (r.one == '?') can = o.loosest < 14;
                else can = r.binds != 0 && r.binds < 15 && o.loosest <= r.binds;
            }
            if (can) {
                drop[o.at] = drop[i] = true;
                if (!open.empty()) open.back().loosest = std::max(open.back().loosest, o.loosest);   // what stood in them now stands beside what is around them
            }
            continue;
        }
        if (open.empty() || c == '.') continue;
        const int b = c == '!' || c == '~' || ((c == '-' || c == '+') && sign(i)) ? 2 : t[i].binds;
        open.back().loosest = std::max(open.back().loosest, b == 0 ? 16 : b);   // (`;`: no expression)
    }
}

// Which things of the text `main` reaches: a mark for each item.
std::vector<bool> reached_items(const Parsed& p) {
    const size_t n = p.items.size();
    std::vector<bool> keep(n, false);
    std::unordered_multimap<std::string_view, size_t> by_name;   // what a word may stand for
    bool may[1024] = {};                                         // a word that is none of them is mostly told from here
    auto mark = [](std::string_view w) { return (w.size() * 37 + size_t(uint8_t(w.back())) * 5 + size_t(uint8_t(w[w.size() / 2])) * 11) & 1023; };
    auto stands_for = [&](std::string_view w, size_t k) { if (!w.empty()) { by_name.emplace(w, k); may[mark(w)] = true; } };
    std::vector<size_t> work;
    for (size_t k = 0; k < n; ++k) {
        const Item& it = p.items[k];
        if (it.kind == Item::Fixed || (it.kind == Item::Func && it.name == "main")) { keep[k] = true; work.push_back(k); }
        else if (it.kind != Item::Decl) stands_for(it.name, k);
        else if (p.is(it.first, "struct")) stands_for(p.word(it.first + 1), k);
        else   // the names of `vec3 c = vec3(0.0), d;`: a word before one of , ; = [ . A word of a start value may be taken for one: then the line stays, no harm
            for (size_t i = it.first; i < it.last; ++i)
                if (const char c = p.t[i + 1].one; p.t[i].kind == Tk::Word && (c == ',' || c == ';' || c == '=' || c == '[')) stands_for(p.word(i), k);
    }
    auto named = [&](std::string_view w) {
        if (!may[mark(w)]) return;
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
            if (p.t[i].kind == Tk::Word && !(i > it.first && p.t[i - 1].one == '.')) named(p.word(i));
    }
    return keep;
}

// The items that are kept (all of them without a list), written as short as they go.
std::string tight_items(const Parsed& p, const std::vector<bool>* keep) {
    const std::string& g = p.g;
    std::string out;
    out.reserve(g.size());
    std::vector<bool> drop(p.t.size(), false);
    for (size_t k = 0; k < p.items.size(); ++k) {
        if (keep && !(*keep)[k]) continue;
        const Item& it = p.items[k];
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
            const Tok& w = p.t[i];
            if (before && before->at + before->len != w.at) {   // two words, or two marks that would read as one, need what stood between them
                const char a = g[before->at + before->len - 1], b = g[w.at];
                if ((word_char(a) && word_char(b)) || one_mark(a, b) || (before->kind == Tk::Num && b == '.')) out += ' ';
            }
            out.append(g, w.at, w.len);
            before = &w;
        }
        out += '\n';
    }
    return out;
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
    const std::vector<bool> keep = reached_items(p);
    const size_t n = p.items.size();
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
    if (p.whole) g = tight_items(p, nullptr);
}

void glsl_shorten(std::string& g) {
    const GlslText kind = glsl_text_kind();
    if (kind == GlslText::Reached) glsl_drop_unreached(g);
    if (kind != GlslText::Short) return;
    const Parsed p(g);
    if (!p.whole) return;
    const std::vector<bool> keep = reached_items(p);
    g = tight_items(p, &keep);
}

}  // namespace ember::console
