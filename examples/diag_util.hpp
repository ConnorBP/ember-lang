// Shared diagnostic spelling for the native tools: `path:line:col: msg`, with
// the ORIGINAL file/line after `import` (GA-DIAG-01). See src/source_map.hpp.
#pragma once
#include "../src/parser.hpp"
#include "../src/source_map.hpp"
#include <string>
#include <vector>

namespace ember {

// One "P:L:C: msg" per parse error (falls back to the single err_line/err_col
// plus the bare message if `errors` is empty).
inline std::vector<std::string> parse_diag_lines(const SourceMap& m, const ParseResult& pr) {
    std::vector<std::string> v;
    for (const auto& e : pr.errors) v.push_back(format_diag(m, e.line, e.col, e.msg));
    if (v.empty()) v.push_back(format_diag(m, pr.err_line, pr.err_col, pr.error));
    return v;
}

// First entry bare, further entries on their own line indented by two spaces.
inline std::string parse_diag_text(const SourceMap& m, const ParseResult& pr) {
    std::string out;
    for (const auto& l : parse_diag_lines(m, pr)) {
        if (!out.empty()) out += "\n  ";
        out += l;
    }
    return out;
}

} // namespace ember
