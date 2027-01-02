#include "import.hpp"
#include "source_map.hpp"
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <filesystem>
#include <regex>
#include <cctype>
#include <cstdint>
#include <system_error>

namespace ember {

namespace fs = std::filesystem;

// Upper bound on a single imported file. Matches the order of magnitude of the
// lexer's own limits (1 MiB per string literal): an import is source text, not
// a data blob, and an unbounded read lets a script exhaust host memory.
static constexpr std::uintmax_t MAX_IMPORT_FILE_BYTES = 16u * 1024u * 1024u;  // 16 MiB
// Upper bound on the fully-inlined result across all imports.
static constexpr std::size_t MAX_IMPORT_TOTAL_BYTES = 64u * 1024u * 1024u;    // 64 MiB
// Upper bound on import nesting (a imports b imports c ...). Each level is a
// native recursion in resolve_imports_rec.
static constexpr int MAX_IMPORT_DEPTH = 64;

// Read an imported file's full contents. Only regular files are accepted (a
// FIFO would block forever, a device like /dev/zero never ends), and the size
// is capped both before the read and during it (the file may grow between the
// stat and the read).
static std::string read_import_file(const std::string& path, const std::string& shown) {
    std::error_code ec;
    fs::file_status st = fs::status(path, ec);
    if (ec || !fs::exists(st))
        throw std::runtime_error("cannot open '" + shown + "'");
    if (!fs::is_regular_file(st))
        throw std::runtime_error("'" + shown + "' is not a regular file");
    std::uintmax_t sz = fs::file_size(path, ec);
    if (ec)
        throw std::runtime_error("cannot stat '" + shown + "'");
    if (sz > MAX_IMPORT_FILE_BYTES)
        throw std::runtime_error("'" + shown + "' exceeds the " +
                                 std::to_string(MAX_IMPORT_FILE_BYTES / (1024 * 1024)) +
                                 " MiB import size limit");
    std::ifstream f(path, std::ios::binary);
    if (!f) throw std::runtime_error("cannot open '" + shown + "'");
    std::string out;
    out.resize(static_cast<std::size_t>(sz));
    f.read(out.data(), static_cast<std::streamsize>(sz));
    out.resize(static_cast<std::size_t>(f.gcount()));
    // Anything beyond the stat'd size means the file grew: reject rather than
    // read an unbounded amount.
    if (f && f.peek() != std::char_traits<char>::eof())
        throw std::runtime_error("'" + shown + "' changed size while being read");
    return out;
}

namespace {

// Lexical state carried ACROSS lines by the import scanner. It mirrors the
// lexer (lexer.cpp) closely enough to know whether a line STARTS inside a
// multi-line construct: an `import "...";` line is only honoured when it
// begins in normal code. Otherwise text inside a raw string r"""...""" or a
// block comment that happens to look like an import line would be replaced
// by the named file's contents — reading arbitrary host files into a script
// string with no capability check.
struct ScanState {
    enum Mode { Code, BlockComment, PlainString, RawString, FString } mode = Code;
    int fbrace = 0;          // FString: interpolation brace depth
    bool fnested = false;    // FString: inside a nested "..." within an interpolation
};

// Advance `st` over one line (without its trailing '\n').
void scan_line(const std::string& line, ScanState& st) {
    const size_t n = line.size();
    size_t i = 0;
    while (i < n) {
        char c = line[i];
        switch (st.mode) {
        case ScanState::BlockComment:
            if (c == '*' && i + 1 < n && line[i + 1] == '/') { st.mode = ScanState::Code; i += 2; }
            else ++i;
            continue;
        case ScanState::RawString:
            if (c == '"' && i + 2 < n && line[i + 1] == '"' && line[i + 2] == '"') { st.mode = ScanState::Code; i += 3; }
            else ++i;
            continue;
        case ScanState::PlainString:
            if (c == '\\') { i += 2; continue; }  // escape (a trailing '\' continues onto the next line)
            if (c == '"') st.mode = ScanState::Code;
            ++i;
            continue;
        case ScanState::FString:
            if (st.fnested) {
                if (c == '\\') { i += 2; continue; }
                if (c == '"') st.fnested = false;
                ++i;
                continue;
            }
            if (st.fbrace == 0) {
                if (c == '"') { st.mode = ScanState::Code; ++i; continue; }
                if ((c == '{' || c == '}') && i + 1 < n && line[i + 1] == c) { i += 2; continue; }
                if (c == '{') st.fbrace = 1;
                ++i;
                continue;
            }
            if (c == '"') st.fnested = true;
            else if (c == '{') ++st.fbrace;
            else if (c == '}') --st.fbrace;
            ++i;
            continue;
        case ScanState::Code:
            break;
        }
        // ScanState::Code
        if (c == '/' && i + 1 < n && line[i + 1] == '/') return;  // line comment: rest of line
        if (c == '/' && i + 1 < n && line[i + 1] == '*') { st.mode = ScanState::BlockComment; i += 2; continue; }
        if (c == 'f' && i + 1 < n && line[i + 1] == '"') {
            st.mode = ScanState::FString; st.fbrace = 0; st.fnested = false; i += 2; continue;
        }
        if (c == 'r' && i + 3 < n && line[i + 1] == '"' && line[i + 2] == '"' && line[i + 3] == '"') {
            st.mode = ScanState::RawString; i += 4; continue;
        }
        if (std::isalnum(static_cast<unsigned char>(c)) || c == '_') {
            // identifier / keyword / number: consume as a unit so a trailing
            // 'f'/'r' is not mistaken for a string prefix (the lexer only
            // recognises f"/r""" at the start of a token).
            while (i < n && (std::isalnum(static_cast<unsigned char>(line[i])) || line[i] == '_')) ++i;
            continue;
        }
        if (c == '"') { st.mode = ScanState::PlainString; ++i; continue; }
        if (c == '\'') {
            // a character literal ('A', '\n', '\x41'): a quote in it opens no string
            size_t e = i + 1;
            if (e < n && line[e] == '\\') {
                if (e + 3 < n && line[e + 1] == 'x' && std::isxdigit(static_cast<unsigned char>(line[e + 2])) &&
                    std::isxdigit(static_cast<unsigned char>(line[e + 3]))) e += 4;
                else e += 2;
            } else if (e < n && line[e] != '\'') {
                ++e;
            } else {
                e = n;
            }
            if (e < n && line[e] == '\'') { i = e + 1; continue; }
        }
        ++i;
    }
}

// Source-map recording state shared across the recursion (all null/0 when the
// caller did not ask for a map).
struct MapCtx {
    SourceMap* map = nullptr;
    uint32_t out_line = 0;  // output lines emitted so far
    uint32_t file_index(const std::string& d) {
        for (uint32_t i = 0; i < map->files.size(); ++i)
            if (map->files[i] == d) return i;
        map->files.push_back(d);
        return static_cast<uint32_t>(map->files.size() - 1);
    }
    void emit(uint32_t file, uint32_t src_line) {
        ++out_line;
        if (!map) return;
        auto& segs = map->segs;
        if (!segs.empty()) {
            auto& s = segs.back();
            if (s.file == file && s.src_first + s.count == src_line &&
                s.out_first + s.count == out_line) { ++s.count; return; }
        }
        segs.push_back({out_line, 1, file, src_line});
    }
};

std::string resolve_imports_rec(const std::string& src, const std::string& base_dir,
                                std::unordered_set<std::string>& seen, int depth,
                                std::size_t& total, MapCtx& mc, uint32_t file_idx,
                                const std::string& display) {
    if (depth > MAX_IMPORT_DEPTH)
        throw std::runtime_error("nesting exceeds " + std::to_string(MAX_IMPORT_DEPTH) + " levels");
    std::string out;
    out.reserve(src.size());
    std::istringstream in(src);
    std::string line;
    ScanState st;
    uint32_t src_line = 0;
    // matches:  import "path";   (optional leading whitespace)
    static const std::regex re(R"re(^\s*import\s+"([^"]+)"\s*;\s*$)re");
    auto append = [&](const std::string& s) {
        total += s.size();
        if (total > MAX_IMPORT_TOTAL_BYTES) {
            if (mc.map && mc.map->err_line == 0 && src_line > 0) {
                mc.map->err_file = display;
                mc.map->err_line = src_line;
            }
            throw std::runtime_error("inlined source exceeds the " +
                                     std::to_string(MAX_IMPORT_TOTAL_BYTES / (1024 * 1024)) +
                                     " MiB limit");
        }
        out += s;
    };
    while (std::getline(in, line)) {
        ++src_line;
        const bool line_starts_in_code = (st.mode == ScanState::Code);
        std::smatch m;
        if (line_starts_in_code && std::regex_match(line, m, re)) {
            // An import line is self-contained (balanced quotes), so the
            // lexical state after it is unchanged (still Code).
            std::string rel = m[1].str();
            try {
                // resolve relative to base_dir (or absolute)
                fs::path p = fs::path(rel);
                if (p.is_relative()) p = fs::path(base_dir) / p;
                std::string canon = fs::weakly_canonical(p).string();
                if (seen.count(canon)) {
                    // already inlined (idempotent import) - skip, emitting nothing
                    continue;
                }
                // cycle check: if we're currently inlining this file (on the stack),
                // seen would have it - but we add to seen BEFORE recursing, so a
                // true cycle (a->b->a) hits the "already inlined" branch above and
                // skips. That's idempotent, not cycle-rejecting. For v1 textual
                // include, idempotent-skip is the right behavior (matches #include
                // guards). True cycles can't happen with idempotent skipping.
                seen.insert(canon);
                // One path style in every message: the importer's display path
                // joined with the written path, never the absolute canonical one.
                fs::path rp(rel);
                std::string sub_display = rp.is_absolute()
                    ? rel
                    : (display.empty() ? rel
                       : (fs::path(display).parent_path() / rp).lexically_normal().generic_string());
                std::string content = read_import_file(canon, sub_display);
                std::string sub_dir = fs::path(canon).parent_path().string();
                uint32_t sub_idx = file_idx;
                if (mc.map) sub_idx = mc.file_index(sub_display);
                append("// --- begin import: " + canon + " ---\n");
                mc.emit(file_idx, src_line);
                std::string inlined = resolve_imports_rec(content, sub_dir, seen, depth + 1, total,
                                                          mc, sub_idx, sub_display);
                out += inlined;  // already counted in `total` by the nested call
                append("// --- end import: " + canon + " ---\n");
                mc.emit(file_idx, src_line);
            } catch (...) {
                // Record the failing import statement (innermost wins).
                if (mc.map && mc.map->err_line == 0) {
                    mc.map->err_file = display;
                    mc.map->err_line = src_line;
                }
                throw;
            }
        } else {
            scan_line(line, st);
            // A plain string may only span lines via a trailing '\'; the
            // lexer rejects a bare newline inside one. Keep treating the next
            // line as string text either way (conservative: fewer imports
            // honoured, never more).
            line += '\n';
            append(line);
            mc.emit(file_idx, src_line);
        }
    }
    return out;
}

} // namespace

// scan `src` for `import "path";` lines and inline them. Recursive.
// Uses a line-based scan (imports must be on their own line, matching
// the AngelScript/native-JIT-language convention), tracking just enough
// lexical state to ignore import-looking lines inside raw strings, block
// comments and multi-line string literals. No expression-level imports.
std::string resolve_imports(const std::string& src, const std::string& base_dir,
                            std::unordered_set<std::string>& seen) {
    std::size_t total = 0;
    MapCtx mc;
    return resolve_imports_rec(src, base_dir, seen, 0, total, mc, 0, std::string());
}

std::string resolve_imports(const std::string& src, const std::string& base_dir,
                            std::unordered_set<std::string>& seen, SourceMap* map,
                            const std::string& root_display) {
    if (!map) return resolve_imports(src, base_dir, seen);
    map->files.assign(1, root_display);
    map->segs.clear();
    map->err_file.clear();
    map->err_line = 0;
    std::size_t total = 0;
    MapCtx mc;
    mc.map = map;
    return resolve_imports_rec(src, base_dir, seen, 0, total, mc, 0, root_display);
}

} // namespace ember
