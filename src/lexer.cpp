#include "lexer.hpp"
#include <array>
#include <cmath>
#include <cctype>
#include <cstring>
#include <stdexcept>
#include <unordered_map>
#include <charconv>
#include <locale>
#include <sstream>
#include <system_error>

namespace ember {

// Locale-independent, fully-consumed decimal float parse. std::stod honours
// the C global locale (a host that calls setlocale(LC_NUMERIC, "de_DE") would
// make `1.5` lex as 1.0) and does not report how much of the text it
// consumed. Prefer std::from_chars (locale-free, exact consumption) when the
// standard library implements the floating-point overload; otherwise fall
// back to a classic-locale stream parse with the same full-consumption check.
static bool parse_float_literal(const std::string& text, double& out) {
    if (text.empty()) return false;
#if defined(__cpp_lib_to_chars) && __cpp_lib_to_chars >= 201611L
    double v = 0.0;
    const char* first = text.data();
    const char* last = text.data() + text.size();
    auto res = std::from_chars(first, last, v, std::chars_format::general);
    if (res.ec != std::errc() || res.ptr != last) return false;
    out = v;
    return true;
#else
    std::istringstream iss(text);
    iss.imbue(std::locale::classic());
    double v = 0.0;
    iss >> v;
    if (iss.fail()) {
        // libc++ calls a subnormal value (1.0e-310) out of range although it has stored the right number; from_chars takes it.
        if (std::fpclassify(v) != FP_SUBNORMAL) return false;
        iss.clear();
    }
    if (iss.peek() != std::char_traits<char>::eof()) return false;  // trailing junk
    out = v;
    return true;
#endif
}


static const std::unordered_map<std::string, Tk>& keywords() {
    static const std::unordered_map<std::string, Tk> m = {
        {"fn",Tk::Kw_fn},{"struct",Tk::Kw_struct},{"global",Tk::Kw_global},
        {"let",Tk::Kw_let},{"mut",Tk::Kw_mut},
        {"const",Tk::Kw_const},{"constexpr",Tk::Kw_constexpr},{"defer",Tk::Kw_defer},
        {"priv",Tk::Kw_priv},{"static_assert",Tk::Kw_static_assert},{"namespace",Tk::Kw_namespace},
        {"if",Tk::Kw_if},{"else",Tk::Kw_else},{"while",Tk::Kw_while},{"do",Tk::Kw_do},
        {"for",Tk::Kw_for},{"switch",Tk::Kw_switch},{"case",Tk::Kw_case},{"default",Tk::Kw_default},
        {"break",Tk::Kw_break},{"continue",Tk::Kw_continue},{"return",Tk::Kw_return},
        {"as",Tk::Kw_as},{"auto",Tk::Kw_auto},{"in",Tk::Kw_in},
        {"try",Tk::Kw_try},{"catch",Tk::Kw_catch},{"throw",Tk::Kw_throw},
        {"yield",Tk::Kw_yield},
        {"true",Tk::Kw_true},{"false",Tk::Kw_false},
        {"sizeof",Tk::Kw_sizeof},{"offsetof",Tk::Kw_offsetof},
        {"link",Tk::Kw_link},
        {"enum",Tk::Kw_enum},
        {"match",Tk::Kw_match},
        {"new",Tk::Kw_new},{"delete",Tk::Kw_delete},{"null",Tk::Kw_null},
        {"bool",Tk::Kw_bool},
        {"i8",Tk::Kw_i8},{"i16",Tk::Kw_i16},{"i32",Tk::Kw_i32},{"i64",Tk::Kw_i64},
        {"u8",Tk::Kw_u8},{"u16",Tk::Kw_u16},{"u32",Tk::Kw_u32},{"u64",Tk::Kw_u64},
        {"f32",Tk::Kw_f32},{"f64",Tk::Kw_f64},{"void",Tk::Kw_void},
    };
    return m;
}

// The kind of a word. Most words are names: one look at the first letter and the length says so for nearly all of them, without a hash and a compare.
static Tk word_kind(const std::string& id) {
    static const std::array<uint32_t, 128> lengths = [] {   // first letter -> bit n: there is a keyword of n letters
        std::array<uint32_t, 128> a{};
        for (const auto& kv : keywords()) a[size_t(kv.first[0])] |= uint32_t(1) << kv.first.size();
        return a;
    }();
    if (id.size() >= 32 || !(lengths[size_t(static_cast<unsigned char>(id[0])) & 127] >> id.size() & 1)) return Tk::Ident;
    const auto it = keywords().find(id);
    return it != keywords().end() ? it->second : Tk::Ident;
}

// Letters, digits and '_': what a word goes on with. ASCII only, whatever the C locale says.
static bool is_word_byte(char ch) {
    static const std::array<bool, 256> t = [] {
        std::array<bool, 256> a{};
        for (int c = '0'; c <= '9'; ++c) a[size_t(c)] = true;
        for (int c = 'a'; c <= 'z'; ++c) a[size_t(c)] = a[size_t(c - 'a' + 'A')] = true;
        a['_'] = true;
        return a;
    }();
    return t[static_cast<unsigned char>(ch)];
}

const char* tok_spelling(Tk k) {
    switch (k) {
    case Tk::Eof: return "eof";
    case Tk::IntLit: return "int"; case Tk::FloatLit: return "float";
    case Tk::StringLit: return "string"; case Tk::FStringLit: return "fstring";
    case Tk::RawStringLit: return "rawstring";
    case Tk::BoolLit: return "bool"; case Tk::Ident: return "ident";
    case Tk::LParen: return "("; case Tk::RParen: return ")";
    case Tk::LBrace: return "{"; case Tk::RBrace: return "}";
    case Tk::LBracket: return "["; case Tk::RBracket: return "]";
    case Tk::Comma: return ","; case Tk::Semicolon: return ";";
    case Tk::Colon: return ":"; case Tk::DoubleColon: return "::"; case Tk::Arrow: return "->"; case Tk::FatArrow: return "=>";
    case Tk::Dot: return "."; case Tk::DotDot: return "..";
    case Tk::Plus: return "+"; case Tk::Minus: return "-";
    case Tk::Star: return "*"; case Tk::Slash: return "/";
    case Tk::Percent: return "%"; case Tk::Assign: return "=";
    case Tk::Eq: return "=="; case Tk::Neq: return "!=";
    case Tk::Lt: return "<"; case Tk::Le: return "<=";
    case Tk::Gt: return ">"; case Tk::Ge: return ">=";
    case Tk::AndAnd: return "&&"; case Tk::OrOr: return "||"; case Tk::Not: return "!";
    case Tk::Amp: return "&"; case Tk::Pipe: return "|";
    case Tk::Caret: return "^"; case Tk::Tilde: return "~";
    case Tk::Shl: return "<<"; case Tk::Shr: return ">>";
    case Tk::Inc: return "++"; case Tk::Dec: return "--";
    case Tk::Question: return "?";
    case Tk::PlusAssign: return "+="; case Tk::MinusAssign: return "-=";
    case Tk::StarAssign: return "*="; case Tk::SlashAssign: return "/=";
    case Tk::PercentAssign: return "%="; case Tk::At: return "@";
    case Tk::AmpAssign: return "&="; case Tk::PipeAssign: return "|=";
    case Tk::CaretAssign: return "^="; case Tk::ShlAssign: return "<<="; case Tk::ShrAssign: return ">>=";
    case Tk::Kw_enum: return "enum";
    case Tk::Kw_match: return "match";
    case Tk::Kw_priv: return "priv";
    case Tk::Kw_static_assert: return "static_assert";
    case Tk::Kw_namespace: return "namespace";
    case Tk::Kw_try: return "try";
    case Tk::Kw_catch: return "catch";
    case Tk::Kw_throw: return "throw";
    case Tk::Kw_yield: return "yield";
    case Tk::Kw_new: return "new";
    case Tk::Kw_delete: return "delete";
    case Tk::Kw_null: return "null";
    default:   // the other keywords as they are written
        for (const auto& kv : keywords()) if (kv.second == k) return kv.first.c_str();
        return "kw";
    }
}

LexResult tokenize(std::string_view src, const char*) {
    LexResult r;
    // Room for a token per two and a half bytes: the bundled games have one per 2.8 to 8 (they come without indentation). A list that grows by doubling writes everything
    // twice, into pages nobody has touched before, and that was 40 % of the lexer's time; memory that is reserved and not used costs nothing.
    r.toks.reserve(std::min<size_t>(src.size() / 5 * 2 + 16, size_t(1) << 20));   // (at most 1 Mi tokens up front: a long text of comments and blanks does not get 56 bytes for every third byte)
    size_t i = 0;
    uint32_t line = 1, col = 1;
    auto adv = [&](size_t n){ i += n; col += uint32_t(n); };
    auto push = [&](Tk k, std::string t){ r.toks.push_back({k, std::move(t), line, col}); };

    // 1 MiB cap on any single string-literal token's decoded/text body
    // (audit LOW finding: prevent memory-exhaustion DoS from a pathologically
    // long literal). Enforced uniformly across plain, f-, and raw strings,
    // including nested quoted text inside f-string interpolations.
    static constexpr size_t MAX_STRING_LITERAL = 1 << 20;  // 1 MiB

    while (i < src.size()) {
        char c = src[i];
        // whitespace
        if (c == ' ' || c == '\t' || c == '\r') { adv(1); continue; }
        if (c == '\n') { ++line; col = 1; ++i; continue; }
        // line comment
        if (c == '/' && i + 1 < src.size() && src[i+1] == '/') {
            while (i < src.size() && src[i] != '\n') { ++i; ++col; }
            continue;
        }
        // block comment
        if (c == '/' && i + 1 < src.size() && src[i+1] == '*') {
            adv(2);
            while (i + 1 < src.size() && !(src[i] == '*' && src[i+1] == '/')) {
                if (src[i] == '\n') { ++line; col = 1; } else { ++col; }
                ++i;
            }
            if (i + 1 < src.size()) adv(2); else { r.ok = false; r.error = "unterminated block comment"; r.err_line = line; r.err_col = col; return r; }
            continue;
        }
        // annotation @
        if (c == '@') { push(Tk::At, "@"); adv(1); continue; }
        // f-string: brace-depth + quote-aware body scan (Item D). Checked
        // BEFORE the identifier branch below - 'f' is alphabetic, so without
        // this ordering the identifier loop would greedily consume just the
        // bare letter 'f' as its own Ident token and leave the following
        // '"..."' as a completely separate (and un-triggered) plain string
        // literal, meaning f-strings would never actually reach this branch
        // at all (this exact bug existed until Item D first exercised it -
        // f-strings were lexed-but-dead-code before, so nothing had ever hit
        // this ordering issue). At depth 0 (scanning literal text) a bare
        // '"' is the real terminator and a doubled '{{'/'}}' collapses to
        // one literal brace. At depth > 0 (inside an interpolation) a '"'
        // starts a NESTED plain string literal that must be scanned to its
        // own matching close quote (mirroring the plain-StringLit branch
        // further below) before resuming the outer scan - otherwise a nested
        // string's own quote would wrongly terminate the whole f-string
        // early. The token's `.text` stays raw/un-decoded throughout
        // (including nested-string escapes) - the parser's split step
        // re-lexes each interpolation span from scratch, so decoding here
        // too would double-unescape.
        if (c == 'f' && i + 1 < src.size() && src[i+1] == '"') {
            uint32_t sl = line, sc = col; adv(2);
            std::string s;
            int brace_depth = 0;
            for (;;) {
                if (i >= src.size()) { r.ok = false; r.error = "unterminated f-string"; r.err_line = sl; r.err_col = sc; return r; }
                char ch = src[i];
                if (s.size() >= MAX_STRING_LITERAL) {
                    r.ok = false;
                    r.error = "f-string literal exceeds the 1MB maximum (possible memory-exhaustion attempt)";
                    r.err_line = sl; r.err_col = sc; return r;
                }
                if (brace_depth == 0) {
                    if (ch == '"') break; // real terminator
                    if (ch == '{') {
                        if (i + 1 < src.size() && src[i+1] == '{') { s.push_back('{'); adv(2); continue; }
                        brace_depth = 1; s.push_back(ch); adv(1); continue;
                    }
                    if (ch == '}') {
                        if (i + 1 < src.size() && src[i+1] == '}') { s.push_back('}'); adv(2); continue; }
                        s.push_back(ch); adv(1); continue; // unmatched '}' at depth 0 - parser's split step reports this
                    }
                    s.push_back(ch); (ch == '\n' ? (++line, col=1) : ++col); ++i; continue;
                }
                // brace_depth > 0: inside an interpolated expression
                if (ch == '"') {
                    s.push_back(ch); adv(1);
                    while (i < src.size() && src[i] != '"') {
                        if (s.size() >= MAX_STRING_LITERAL) {
                            r.ok = false;
                            r.error = "f-string literal exceeds the 1MB maximum (possible memory-exhaustion attempt)";
                            r.err_line = sl; r.err_col = sc; return r;
                        }
                        if (src[i] == '\\' && i + 1 < src.size()) { s.push_back(src[i]); s.push_back(src[i+1]); adv(2); continue; }
                        s.push_back(src[i]); (src[i] == '\n' ? (++line, col=1) : ++col); ++i;
                    }
                    if (i >= src.size()) { r.ok = false; r.error = "unterminated string literal inside f-string"; r.err_line = sl; r.err_col = sc; return r; }
                    s.push_back('"'); adv(1);
                    continue;
                }
                if (ch == '{') { ++brace_depth; s.push_back(ch); adv(1); continue; }
                if (ch == '}') { --brace_depth; s.push_back(ch); adv(1); continue; }
                s.push_back(ch); (ch == '\n' ? (++line, col=1) : ++col); ++i;
            }
            adv(1); // closing outer "
            r.toks.push_back({Tk::FStringLit, s, sl, sc});
            continue;
        }
        // raw triple-quoted string: r"""...""" - every byte between the
        // delimiters is taken completely literally (no escape processing at
        // all, not even for a backslash), closing only at the next literal
        // '"""'. This is the opt-in for real embedded newlines/backslashes:
        // a PLAIN string below now requires an explicit '\' line-
        // continuation to span more than one physical line, so anything that
        // actually wants free-form multi-line text (or a run of literal
        // backslashes, e.g. a Windows path) reaches for this instead. Checked
        // before the identifier branch below - 'r' is alphabetic, so without
        // this ordering the identifier loop would just consume 'r' as its
        // own Ident token and leave the '"""...' behind as unrelated tokens.
        if (c == 'r' && i + 3 < src.size() && src[i+1] == '"' && src[i+2] == '"' && src[i+3] == '"') {
            uint32_t sl = line, sc = col; adv(4);
            std::string s;
            while (i < src.size() &&
                   !(src[i] == '"' && i + 2 < src.size() && src[i+1] == '"' && src[i+2] == '"')) {
                if (s.size() >= MAX_STRING_LITERAL) {
                    r.ok = false;
                    r.error = "raw string literal exceeds the 1MB maximum (possible memory-exhaustion attempt)";
                    r.err_line = sl; r.err_col = sc; return r;
                }
                s.push_back(src[i]); (src[i] == '\n' ? (++line, col=1) : ++col); ++i;
            }
            if (i + 2 >= src.size() || src[i] != '"' || src[i+1] != '"' || src[i+2] != '"') {
                r.ok = false; r.error = "unterminated raw string literal"; r.err_line = sl; r.err_col = sc; return r;
            }
            adv(3); // closing """
            r.toks.push_back({Tk::RawStringLit, s, sl, sc});
            continue;
        }
        // identifier / keyword
        if (is_word_byte(c) && !(c >= '0' && c <= '9')) {
            uint32_t sl = line, sc = col; size_t s = i;
            size_t e = i + 1;
            while (e < src.size() && is_word_byte(src[e])) ++e;
            adv(e - i);
            std::string id(src.substr(s, i - s));
            const Tk k = word_kind(id);
            Token t{k, std::move(id), sl, sc};
            if (k == Tk::Kw_true)  { t.bvalue = true;  t.kind = Tk::BoolLit; }
            if (k == Tk::Kw_false) { t.bvalue = false; t.kind = Tk::BoolLit; }
            r.toks.push_back(std::move(t));
            continue;
        }
        // number (int or float, with optional type suffix; hex with 0x prefix)
        if (std::isdigit((unsigned char)c)) {
            uint32_t sl = line, sc = col;
            bool isfloat = false;
            // GA-LANG-05: a digit run may hold single `_` separators between digits (1_000_000, 0xFF_FF).
            // Consumes the run and reports a misplaced `_`; `text` gets the digits without the separators.
            auto scan_run = [&](bool (*is_dig)(unsigned char), std::string& text) -> bool {
                const size_t b = i;
                while (i < src.size() && (is_dig((unsigned char)src[i]) || src[i] == '_')) adv(1);
                const std::string_view run = src.substr(b, i - b);
                if (!run.empty() && (run.front() == '_' || run.back() == '_' || run.find("__") != std::string_view::npos)) {
                    r.ok = false; r.error = "a digit separator `_` must sit between two digits (like 1_000_000)";
                    r.err_line = sl; r.err_col = sc; return false;
                }
                for (char ch : run) if (ch != '_') text.push_back(ch);
                return true;
            };
            auto is_dec = [](unsigned char ch) { return std::isdigit(ch) != 0; };
            auto is_hex = [](unsigned char ch) { return std::isxdigit(ch) != 0; };
            auto is_bin = [](unsigned char ch) { return ch == '0' || ch == '1'; };
            // hex prefix 0x / 0X, binary prefix 0b / 0B
            if (c == '0' && i + 1 < src.size() && (src[i+1] == 'x' || src[i+1] == 'X' || src[i+1] == 'b' || src[i+1] == 'B')) {
                const bool hex = (src[i+1] == 'x' || src[i+1] == 'X');
                adv(2);
                std::string digs;
                if (!scan_run(hex ? +is_hex : +is_bin, digs)) return r;
                if (digs.empty()) {
                    r.ok = false; r.error = hex ? "hex literal requires at least one digit"
                                                : "binary literal requires at least one digit (0 or 1)";
                    r.err_line = sl; r.err_col = sc; return r;
                }
                if (i < src.size() && (std::isalnum((unsigned char)src[i]) || src[i] == '_')) {
                    r.ok = false;
                    r.error = hex ? "unsupported or malformed hex literal suffix"
                                  : (std::isdigit((unsigned char)src[i]) ? "a binary literal holds only the digits 0 and 1"
                                                                         : "unsupported or malformed binary literal suffix");
                    r.err_line = sl; r.err_col = sc; return r;
                }
                std::string num = std::string(hex ? "0x" : "0b") + digs;
                Token t{Tk::IntLit, num, sl, sc};
                try {
                    size_t used = 0;
                    unsigned long long value = std::stoull(digs, &used, hex ? 16 : 2);
                    if (used != digs.size()) throw std::invalid_argument("trailing input");
                    t.ivalue = int64_t(value);
                } catch (const std::exception&) {
                    r.ok = false; r.error = "integer literal out of range or malformed: " + num; r.err_line = sl; r.err_col = sc; return r;
                }
                r.toks.push_back(std::move(t));
                continue;
            }
            std::string numtxt;
            if (!scan_run(+is_dec, numtxt)) return r;
            if (i < src.size() && src[i] == '.') {
                // distinguish '.' (float) from '..' (slice view) - only consume if not '..'
                if (i + 1 < src.size() && src[i+1] == '.') {
                    // '..' belongs to the next token (slice view); do not consume here
                } else {
                    isfloat = true; adv(1); numtxt.push_back('.');
                    if (!scan_run(+is_dec, numtxt)) return r;
                }
            }
            // exponent e[+-]?digits (after an integer or a fraction: 1e3, 1.5e3);
            // an `e` with no digits after it is left for the next token.
            if (i < src.size() && (src[i] == 'e' || src[i] == 'E')) {
                size_t j = i + 1;
                if (j < src.size() && (src[j] == '+' || src[j] == '-')) ++j;
                if (j < src.size() && std::isdigit((unsigned char)src[j])) {
                    isfloat = true; numtxt.append(src.substr(i, j - i)); col += uint32_t(j - i); i = j;
                    while (i < src.size() && std::isdigit((unsigned char)src[i])) { numtxt.push_back(src[i]); adv(1); }
                }
            }
            std::string num = numtxt;   // the digits without any `_` separators
            // Integer-width suffixes are not represented in the AST/type
            // system yet. Reject them consistently for decimal and hex rather
            // than silently consuming and discarding their meaning.
            if (!isfloat && i < src.size() && (src[i] == 'u' || src[i] == 'i')) {
                r.ok = false; r.error = "integer literal width suffixes are unsupported; use an explicit `as` cast";
                r.err_line = sl; r.err_col = sc; return r;
            }
            bool f32_suf = false;
            // 'f' suffix forces f32
            if (i < src.size() && (src[i] == 'f' || src[i] == 'F')) { isfloat = true; f32_suf = true; adv(1); }
            Token t{isfloat ? Tk::FloatLit : Tk::IntLit, num, sl, sc};
            t.f32_suffix = f32_suf;
            if (isfloat) {
                // (num never includes the 'f' suffix - it is consumed after num is taken)
                if (!parse_float_literal(num, t.fvalue)) {
                    r.ok = false; r.error = "floating-point literal out of range or malformed: " + num; r.err_line = sl; r.err_col = sc; return r;
                }
            } else {
                try {
                    // Unsigned parse for the full 64-bit range, same as the hex
                    // path above: a decimal literal has no sign of its own here
                    // (unary minus is a separate token), so any digit run up to
                    // u64::MAX (18446744073709551615) is a legal IntLit - e.g. a
                    // `let x: u64 = 18446744073709551615;` literal. stoll alone
                    // only covers up to i64::MAX and throws std::out_of_range,
                    // uncaught, past that - which used to crash the whole
                    // process (std::terminate) on this exact kind of literal.
                    const unsigned long long uv = std::stoull(num, nullptr, 10);
                    t.ivalue = int64_t(uv);
                    t.wide = uv > (unsigned long long)INT64_MAX;
                } catch (const std::exception&) {
                    r.ok = false; r.error = "integer literal out of range or malformed: " + num; r.err_line = sl; r.err_col = sc; return r;
                }
            }
            r.toks.push_back(std::move(t));
            continue;
        }
        // GA-LANG-05: character literal 'A': one ASCII character (or one escape: \n \t \r \\ \' \" \0 \xNN),
        // the byte value as an integer literal that is typed u8 unless the context asks for another
        // integer type. The token text is the decimal value.
        if (c == '\'') {
            uint32_t sl = line, sc = col; adv(1);
            auto cerr = [&](const std::string& m, uint32_t el, uint32_t ec) { r.ok = false; r.error = m; r.err_line = el; r.err_col = ec; return r; };
            if (i >= src.size() || src[i] == '\n') return cerr("unterminated character literal: close it with a second ' (like 'A')", sl, sc);
            int v = 0;
            if (src[i] == '\\') {
                uint32_t ec = col; adv(1);
                if (i >= src.size()) return cerr("unterminated character literal", sl, sc);
                const char e = src[i];
                switch (e) {
                case 'n': v = '\n'; adv(1); break;
                case 't': v = '\t'; adv(1); break;
                case 'r': v = '\r'; adv(1); break;
                case '\\': v = '\\'; adv(1); break;
                case '\'': v = '\''; adv(1); break;
                case '"': v = '"'; adv(1); break;
                case '0': v = 0; adv(1); break;
                case 'x':
                    adv(1);
                    if (i + 1 < src.size() && std::isxdigit((unsigned char)src[i]) && std::isxdigit((unsigned char)src[i+1])) {
                        v = std::stoi(std::string(src.substr(i, 2)), nullptr, 16); adv(2); break;
                    }
                    return cerr("\\x in a character literal needs exactly two hex digits (like '\\x41')", line, ec);
                default:
                    return cerr(std::string("unknown escape sequence '\\") + e + "' in character literal (valid: \\n \\t \\r \\\\ \\' \\\" \\0 \\xNN)", line, ec);
                }
            } else if (src[i] == '\'') {
                return cerr("empty character literal: put one character between the quotes (like 'A')", sl, sc);
            } else if ((unsigned char)src[i] >= 0x80) {
                return cerr("a character literal holds one ASCII character (a byte from 0 to 127); write a number or \\xNN for other bytes", line, col);
            } else {
                v = (unsigned char)src[i]; adv(1);
            }
            if (i >= src.size() || src[i] != '\'')
                return cerr("a character literal holds exactly one character; use a string (\"...\") for more", sl, sc);
            adv(1);
            Token t{Tk::IntLit, std::to_string(v), sl, sc};
            t.ivalue = v; t.is_char = true;
            r.toks.push_back(std::move(t));
            continue;
        }
        // string literal - single physical line only, unless a line ends in
        // '\' (line continuation: shorthand for writing an actual '\n' -
        // inserts a real newline into the decoded value, just spelled as a
        // trailing backslash + a real source line break instead of the two
        // characters '\' 'n'). A bare, un-escaped newline with no preceding
        // backslash is still a lex error rather than being silently absorbed
        // into the string: previously a plain string could span any number
        // of physical lines just by containing a real newline byte, which
        // made a single missing/misplaced closing quote silently swallow the
        // rest of the file as "string content" instead of failing right
        // where the mistake was. Something that wants free-form embedded
        // newlines without an explicit '\' on every line should reach for a
        // raw string (r"""...""" above) instead.
        if (c == '"') {
            uint32_t sl = line, sc = col; adv(1);
            std::string s;
            while (i < src.size() && src[i] != '"') {
                if (s.size() >= MAX_STRING_LITERAL) {
                    r.ok = false;
                    r.error = "string literal exceeds the 1MB maximum (possible memory-exhaustion attempt)";
                    r.err_line = sl; r.err_col = sc; return r;
                }
                if (src[i] == '\n') {
                    r.ok = false;
                    r.error = "unescaped newline in string literal - end the line with '\\' to continue it, or use a raw string r\"\"\"...\"\"\" for literal embedded newlines";
                    r.err_line = sl; r.err_col = sc; return r;
                }
                if (src[i] == '\\') {
                    adv(1);
                    if (i >= src.size()) break;
                    char e = src[i];
                    if (e == '\n') { s.push_back('\n'); ++line; col = 1; ++i; continue; }  // line continuation: same as an explicit \n
                    // Reject unknown escape sequences rather than silently
                    // dropping the backslash and keeping the raw character
                    // (previously `"\q"` silently became `"q"`, masking a
                    // likely typo such as `\t` misspelled as `\q`). Only the
                    // six documented escapes (n t r \ " 0) plus the line-
                    // continuation form above are valid in a plain string. A
                    // raw string r"""...""" takes every byte literally if a
                    // literal backslash+letter is actually wanted.
                    uint32_t esc_col = col;
                    adv(1);
                    switch (e) {
                    case 'n': s.push_back('\n'); break;
                    case 't': s.push_back('\t'); break;
                    case 'r': s.push_back('\r'); break;
                    case '\\': s.push_back('\\'); break;
                    case '"': s.push_back('"'); break;
                    case '0': s.push_back('\0'); break;
                    case 'x': {   // GA-LANG-05: \xNN, one byte written as two hex digits
                        if (i + 1 < src.size() && std::isxdigit((unsigned char)src[i]) && std::isxdigit((unsigned char)src[i+1])) {
                            s.push_back(char(std::stoi(std::string(src.substr(i, 2)), nullptr, 16)));
                            adv(2);
                            break;
                        }
                        r.ok = false;
                        r.error = "\\x in a string needs exactly two hex digits (like \\x41 or \\xFF)";
                        r.err_line = line; r.err_col = esc_col;
                        return r;
                    }
                    default:
                        r.ok = false;
                        r.error = std::string("unknown escape sequence '\\") + e + "' in string literal (valid: \\n \\t \\r \\\\ \\\" \\0 \\xNN; use a raw string for a literal backslash)";
                        r.err_line = line; r.err_col = esc_col;
                        return r;
                    }
                } else { s.push_back(src[i]); ++col; ++i; }
            }
            if (i >= src.size()) { r.ok = false; r.error = "unterminated string literal"; r.err_line = sl; r.err_col = sc; return r; }
            adv(1); // closing "
            r.toks.push_back({Tk::StringLit, s, sl, sc});
            continue;
        }
        // punctuation / operators
        auto two = [&](char a, char b, Tk k){ if (i+1 < src.size() && src[i]==a && src[i+1]==b) { push(k, std::string{a,b}); adv(2); return true; } return false; };
        auto three = [&](char a, char b, char c, Tk k){ if (i+2 < src.size() && src[i]==a && src[i+1]==b && src[i+2]==c) { push(k, std::string{a,b,c}); adv(3); return true; } return false; };
        switch (c) {
        case '(': push(Tk::LParen,"("); adv(1); continue;
        case ')': push(Tk::RParen,")"); adv(1); continue;
        case '{': push(Tk::LBrace,"{"); adv(1); continue;
        case '}': push(Tk::RBrace,"}"); adv(1); continue;
        case '[': push(Tk::LBracket,"["); adv(1); continue;
        case ']': push(Tk::RBracket,"]"); adv(1); continue;
        case ',': push(Tk::Comma,","); adv(1); continue;
        case ';': push(Tk::Semicolon,";"); adv(1); continue;
        case ':': if (two(':',':',Tk::DoubleColon)) continue; push(Tk::Colon,":"); adv(1); continue;
        case '?': push(Tk::Question,"?"); adv(1); continue;
        case '~': push(Tk::Tilde,"~"); adv(1); continue;
        case '.': if (two('.','.',Tk::DotDot)) continue; push(Tk::Dot,"."); adv(1); continue;
        case '-': if (two('-','-',Tk::Dec)) continue;
                  if (two('-','>',Tk::Arrow)) continue;
                  if (two('-','=',Tk::MinusAssign)) continue;
                  push(Tk::Minus,"-"); adv(1); continue;
        case '+': if (two('+','+',Tk::Inc)) continue;
                  if (two('+','=',Tk::PlusAssign)) continue;
                  push(Tk::Plus,"+"); adv(1); continue;
        case '*': if (two('*','=',Tk::StarAssign)) continue; push(Tk::Star,"*"); adv(1); continue;
        case '/': if (two('/','=',Tk::SlashAssign)) continue; push(Tk::Slash,"/"); adv(1); continue;
        case '%': if (two('%','=',Tk::PercentAssign)) continue; push(Tk::Percent,"%"); adv(1); continue;
        case '=': if (two('=','=',Tk::Eq)) continue; if (two('=','>',Tk::FatArrow)) continue; push(Tk::Assign,"="); adv(1); continue;
        case '!': if (two('!','=',Tk::Neq)) continue; push(Tk::Not,"!"); adv(1); continue;
        case '<': if (three('<','<','=',Tk::ShlAssign)) continue;
                  if (two('<','<',Tk::Shl)) continue;
                  if (two('<','=',Tk::Le)) continue;
                  push(Tk::Lt,"<"); adv(1); continue;
        case '>': if (three('>','>', '=',Tk::ShrAssign)) continue;
                  if (two('>','>',Tk::Shr)) continue;
                  if (two('>','=',Tk::Ge)) continue;
                  push(Tk::Gt,">"); adv(1); continue;
        case '&': if (two('&','&',Tk::AndAnd)) continue;
                  if (two('&','=',Tk::AmpAssign)) continue;
                  push(Tk::Amp,"&"); adv(1); continue;
        case '|': if (two('|','|',Tk::OrOr)) continue;
                  if (two('|','=',Tk::PipeAssign)) continue;
                  push(Tk::Pipe,"|"); adv(1); continue;
        case '^': if (two('^','=',Tk::CaretAssign)) continue;
                  push(Tk::Caret,"^"); adv(1); continue;
        }
        r.ok = false; r.error = std::string("unexpected character '") + c + "'";
        r.err_line = line; r.err_col = col;
        return r;
    }
    r.toks.push_back({Tk::Eof, "", line, col});
    return r;
}

} // namespace ember
