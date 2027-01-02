// console/native/cart_lines.hpp - where a line of a game's joined text is in the files its author wrote.
//
// A game of several files is delivered as one text (web/console/cart_bundle.js): marker lines say where a file begins and ends, and a slim
// text has lost the spaces its lines begin with; its last line, "// --- indentation left out (1:CHECK:LIST) ---", says so. The compiler's
// messages name lines and columns of the joined text. where() gives the file, the line and the column in it, unslim() the text as it was.
// The rule of the indentation (rule 1) is the one of cart_bundle.js, line by line: a change there is a change here
// (console/tests/slim_program_test.cpp compares the two over every game). Header only; only a game that stopped is ever looked up.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ember::pocket::lines {

struct Place {
    std::string file;   // "" when the text is one file: its own line numbers are right as they are
    int line = 0;
    int col = 0;
};

namespace detail {

struct Scan {
    enum Mode { Code, Block, Plain, Raw, FStr } mode = Code;
    int fbrace = 0;
    bool fnested = false;
    struct Open { int at; int inner; bool curly; };
    std::vector<Open> open;      // the brackets that are open: how far in the line stands that opened it, and the lines inside (-1: none yet)
    char last = ';';             // the last sign of code
    bool any = false;            // this line has code
    int cur = 0;                 // how far in this line stands
};

inline bool word(char c) { return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_'; }
inline bool hex(char c) { return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'F') || (c >= 'a' && c <= 'f'); }
inline bool blank(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\v' || c == '\f'; }

inline void scan_line(const char* s, size_t n, Scan& st) {
    size_t i = 0;
    auto at = [&](size_t k) { return k < n ? s[k] : '\0'; };
    while (i < n) {
        const char c = s[i];
        switch (st.mode) {
        case Scan::Block:
            if (c == '*' && at(i + 1) == '/') { st.mode = Scan::Code; i += 2; } else ++i;
            continue;
        case Scan::Raw:
            if (c == '"' && at(i + 1) == '"' && at(i + 2) == '"') { st.mode = Scan::Code; i += 3; } else ++i;
            continue;
        case Scan::Plain:
            if (c == '\\') { i += 2; continue; }
            if (c == '"') st.mode = Scan::Code;
            ++i;
            continue;
        case Scan::FStr:
            if (st.fnested) {
                if (c == '\\') { i += 2; continue; }
                if (c == '"') st.fnested = false;
                ++i;
                continue;
            }
            if (st.fbrace == 0) {
                if (c == '"') { st.mode = Scan::Code; ++i; continue; }
                if ((c == '{' || c == '}') && at(i + 1) == c) { i += 2; continue; }
                if (c == '{') st.fbrace = 1;
                ++i;
                continue;
            }
            if (c == '"') st.fnested = true;
            else if (c == '{') ++st.fbrace;
            else if (c == '}') --st.fbrace;
            ++i;
            continue;
        case Scan::Code: break;
        }
        if (c == '/' && at(i + 1) == '/') return;
        if (c == '/' && at(i + 1) == '*') { st.mode = Scan::Block; i += 2; continue; }
        if (c != ' ' && c != '\t' && c != '\r') { st.last = c; st.any = true; }
        if (c == 'f' && at(i + 1) == '"') { st.mode = Scan::FStr; st.fbrace = 0; st.fnested = false; i += 2; continue; }
        if (c == 'r' && at(i + 1) == '"' && at(i + 2) == '"' && at(i + 3) == '"') { st.mode = Scan::Raw; i += 4; continue; }
        if (word(c)) { while (i < n && word(s[i])) ++i; continue; }
        if (c == '"') { st.mode = Scan::Plain; ++i; continue; }
        if (c == '\'') {
            size_t e = 0;   // where the closing quote of a character literal must stand
            if (at(i + 1) == '\\') e = at(i + 2) == 'x' && hex(at(i + 3)) && hex(at(i + 4)) ? i + 5 : i + 3;
            else if (i + 1 < n && s[i + 1] != '\'') e = i + 2;
            if (e && e < n && s[e] == '\'' && !(static_cast<unsigned char>(s[e - 1]) & 0x80)) { i = e + 1; continue; }
        }
        if (c == '(' || c == '[' || c == '{') st.open.push_back({st.cur, -1, c == '{'});
        else if ((c == ')' || c == ']' || c == '}') && !st.open.empty()) st.open.pop_back();
        ++i;
    }
}

// "// --- begin import: NAME ---" and its like: the name, or "" when the line is not that one
inline std::string marked(const char* s, size_t n, const char* head) {
    const size_t h = std::strlen(head);
    if (n < h + 5 || std::memcmp(s, head, h) != 0 || std::memcmp(s + n - 4, " ---", 4) != 0) return "";
    return std::string(s + h, n - h - 4);
}
inline const char* begin_head() { return "// --- begin import: "; }
inline const char* end_head() { return "// --- end import: "; }
inline const char* skip_head() { return "// --- import skipped (already included): "; }
inline bool is_marker(const char* s, size_t n) {
    return n > 0 && s[0] == '/' && (!marked(s, n, begin_head()).empty() || !marked(s, n, end_head()).empty() || !marked(s, n, skip_head()).empty());
}

inline std::vector<std::pair<size_t, size_t>> split_lines(const char* s, size_t n) {   // (start, length)
    const std::string_view text(s, n);
    std::vector<std::pair<size_t, size_t>> out;
    size_t i = 0;
    while (i < n) {
        const size_t nl = text.find('\n', i), end = nl == std::string_view::npos ? n : nl;
        out.emplace_back(i, end - i);
        i = end + 1;
    }
    return out;
}

// each(line index, text, length, guess or -1, blanks at its start) gives how far in the line stands in the indented text
template <class Each>
void walk(const char* s, const std::vector<std::pair<size_t, size_t>>& ls, Each each) {
    Scan st;
    int step = 4, on = 0, went = -1;
    bool more = false;
    for (size_t i = 0; i < ls.size(); ++i) {
        const char* p = s + ls[i].first;
        const size_t n = ls[i].second;
        const bool code = st.mode == Scan::Code;
        size_t at = 0;
        while (at < n && blank(p[at])) ++at;
        st.cur = 0;
        st.any = false;
        bool note_at = false;   // a line of code that begins with @
        if (!code || at == n || (at == 0 && is_marker(p, n))) {
            scan_line(p, n, st);
            each(i, p, n, -1, at);
        } else {
            const char* b = p + at;
            const size_t bn = n - at;
            size_t closes = 0;
            for (size_t k = 0; k < bn; ++k) {
                if (b[k] == ')' || b[k] == ']' || b[k] == '}') ++closes;
                else if (b[k] != ' ') break;
            }
            const bool note = b[0] == '/' && bn > 1 && (b[1] == '/' || b[1] == '*');
            note_at = b[0] == '@';
            Scan::Open* top = st.open.empty() ? nullptr : &st.open.back();
            bool going = false;
            int guess;
            if (closes) guess = st.open.size() >= closes ? st.open[st.open.size() - closes].at : 0;
            else if (more && (!top || top->curly)) { going = true; guess = went >= 0 ? went : on + step; }
            else guess = !top ? 0 : top->inner >= 0 ? top->inner : top->at + step;
            if (guess > 51) guess = 51;   // as the page's rule: no line goes in further
            const int own = each(i, p, n, guess, at);
            if (!note) {
                if (going) went = own;
                else {
                    went = -1;
                    on = own;
                    if (!closes && top) {
                        if (top->curly && top->inner < 0 && own > top->at) step = own - top->at;
                        top->inner = own;
                    }
                }
            }
            st.cur = own;
            scan_line(p, n, st);
        }
        if (st.any) {
            const char c = st.last;
            more = !(c == ';' || c == '{' || c == '}' || c == ',' || note_at);
            if (!more) went = -1;
        }
    }
}

struct Tail {
    size_t text = 0;       // the length of the text before the last line
    std::string list;
    bool whole = false;    // nobody changed the text since it was made
    bool open = false;     // the indented text has no line end at its end
};
inline bool tail_of(const std::string& src, Tail& t) {
    static const char kHead[] = "// --- indentation left out (1:";
    size_t end = src.size();
    if (end && src[end - 1] == '\n') --end;
    const size_t nl = end ? src.rfind('\n', end - 1) : std::string::npos;
    const size_t from = nl == std::string::npos ? 0 : nl + 1, h = sizeof kHead - 1;
    if (end - from < h + 14 || src.compare(from, h, kHead) != 0 || src.compare(end - 5, 5, ") ---") != 0) return false;
    size_t p = from + h;
    for (int k = 0; k < 8; ++k, ++p)
        if (!((src[p] >= '0' && src[p] <= '9') || (src[p] >= 'a' && src[p] <= 'f'))) return false;
    if (src[p] != ':') return false;
    ++p;
    if (src[p] == '-') { t.open = true; ++p; }
    t.list = src.substr(p, end - 5 - p);
    for (size_t k = 0; k < t.list.size(); ++k) {
        const char c = t.list[k];
        const bool digit = c >= '0' && c <= '9';
        if ((!digit && !word(c)) || c == '_' || (digit && k + 1 == t.list.size())) return false;
    }
    uint32_t sum = 0x811c9dc5u;
    for (size_t k = 0; k < from; ++k) {
        const unsigned char c = static_cast<unsigned char>(src[k]);
        if (c < 0x80) sum = (sum ^ c) * 0x01000193u;
    }
    t.whole = uint32_t(std::strtoul(src.substr(from + h, 8).c_str(), nullptr, 16)) == sum;
    t.text = t.open && from ? from - 1 : from;
    return true;
}

}  // namespace detail

inline bool is_slim(const std::string& src) { detail::Tail t; return detail::tail_of(src, t); }

// The indented text of a slim one, and in `shift` the spaces each of its lines lost; any other text comes back as it is (shift empty).
inline std::string unslim(const std::string& src, std::vector<uint8_t>* shift = nullptr) {
    using namespace detail;
    if (shift) shift->clear();
    Tail t;
    if (!tail_of(src, t)) return src;
    const auto ls = split_lines(src.data(), t.text);
    if (shift) shift->assign(ls.size(), 0);
    std::string out;
    out.reserve(t.text + t.text / 8);
    const std::string list = t.whole ? t.list : std::string();
    size_t p = 0;
    long run = 0;                       // how many lines the rule is right for; -1: to the end
    auto next = [&]() {
        const size_t from = p;
        while (p < list.size() && list[p] <= '9') ++p;
        run = p < list.size() ? (p > from ? std::atol(list.substr(from, p - from).c_str()) : 0) : -1;
    };
    next();
    walk(src.data(), ls, [&](size_t i, const char* s, size_t n, int guess, size_t at) -> int {
        int own = 0;
        if (guess >= 0) {
            if (at) own = int(at);      // this line kept its blanks
            else {
                if (run == 0) { const char c = list[p++]; own = c >= 'a' ? c - 'a' : c - 'A' + 26; next(); }
                else { own = guess; if (run > 0) --run; }
                out.append(size_t(own), ' ');
                if (shift) (*shift)[i] = uint8_t(own > 255 ? 255 : own);
            }
        }
        out.append(s, n);
        if (i + 1 < ls.size() || (t.text && src[t.text - 1] == '\n')) out += '\n';
        return own;
    });
    return out;
}

// The place of a line and column (1-based) of the joined text in the files. A line past the end is the end of the file the text ends with.
inline Place where(const std::string& src, int line, int col) {
    using namespace detail;
    Place at;
    at.line = line;
    at.col = col;
    std::vector<uint8_t> shift;
    Tail t;
    const bool slim = tail_of(src, t);
    if (line < 1 || (!slim && src.find(begin_head()) == std::string::npos)) return at;
    if (slim) unslim(src, &shift);
    const auto ls = split_lines(src.data(), slim ? t.text : src.size());
    if (size_t(line) > ls.size() + 1) at.line = line = int(ls.size()) + 1;
    if (col > 0 && size_t(line) <= shift.size()) at.col = col + shift[size_t(line) - 1];
    std::vector<std::pair<std::string, int>> files{{"main.ember", 0}};   // the file and the lines of it so far
    bool parts = false;
    Scan st;
    for (size_t i = 0; i < ls.size() && i < size_t(line); ++i) {
        const char* p = src.data() + ls[i].first;
        const size_t n = ls[i].second;
        if (st.mode == Scan::Code && n && p[0] == '/') {
            const std::string b = marked(p, n, begin_head()), e = marked(p, n, end_head());
            if (!b.empty()) {
                ++files.back().second;
                parts = true;
                if (i + 1 == size_t(line)) break;   // the import line itself
                files.emplace_back(b, 0);
                continue;
            }
            if (!e.empty() && files.size() > 1) { files.pop_back(); continue; }
        }
        ++files.back().second;
        scan_line(p, n, st);
    }
    if (!parts && src.find(begin_head()) == std::string::npos) return at;
    at.file = files.back().first;
    at.line = files.back().second + (size_t(line) > ls.size() ? 1 : 0);
    return at;
}

// The core's messages ("kind<TAB>line<TAB>col<TAB>words" each) with the file before the line where the text is made of several.
inline std::string in_files(const std::string& src, const std::string& diag) {
    if (src.find(detail::begin_head()) == std::string::npos && !is_slim(src)) return diag;
    std::string out;
    size_t i = 0;
    while (i < diag.size()) {
        size_t e = diag.find('\n', i);
        if (e == std::string::npos) e = diag.size();
        const std::string rec = diag.substr(i, e - i);
        const size_t a = rec.find('\t'), b = a == std::string::npos ? a : rec.find('\t', a + 1), c = b == std::string::npos ? b : rec.find('\t', b + 1);
        const int line = c == std::string::npos ? 0 : std::atoi(rec.c_str() + a + 1);
        if (line > 0) {
            const Place p = where(src, line, std::atoi(rec.c_str() + b + 1));
            out += rec.substr(0, a + 1) + (p.file.empty() ? "" : p.file + ":") + std::to_string(p.line) + "\t" + std::to_string(p.col) + rec.substr(c);
        } else {
            out += rec;
        }
        if (e < diag.size()) out += '\n';
        i = e + 1;
    }
    return out;
}

}  // namespace ember::pocket::lines
