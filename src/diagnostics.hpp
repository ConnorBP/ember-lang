// diagnostics.hpp - Unified diagnostic renderer for CLI and tools (GA-DIAG-02).
//
// Renders parse, sema, import, and runtime diagnostics in one consistent format:
//   - human: path:line:col: error[E0301]: message  (plus optional source line & caret)
//   - json:  single-line JSON object with severity, code, path, line, col, message
//   - tsv:   severity\tcode\tpath\tline\tcol\tmessage
//
// Header-only and dependency-free so ember_cli, LSP/tooling, and embedders share it.
#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>

namespace ember::diag {

enum class Severity : uint8_t {
    Note,
    Warning,
    Error,
};

enum class Format : uint8_t {
    Human,
    Json,
    Tsv,
};

struct Diagnostic {
    Severity severity = Severity::Error;
    std::string code;      // optional stable code, e.g. "E0301"
    std::string path;      // optional file path
    uint32_t line = 0;     // 1-based; 0 = unknown
    uint32_t col = 0;      // 1-based; 0 = unknown
    uint32_t len = 1;      // highlight width in columns (>= 1)
    std::string message;
    std::string snippet;   // optional source text (single line or full file)
};

inline const char* severity_name(Severity s) {
    switch (s) {
    case Severity::Note:    return "note";
    case Severity::Warning: return "warning";
    case Severity::Error:   return "error";
    }
    return "error";
}

inline bool parse_format(std::string_view spec, Format& out) {
    if (spec == "human") { out = Format::Human; return true; }
    if (spec == "json")  { out = Format::Json;  return true; }
    if (spec == "tsv")   { out = Format::Tsv;   return true; }
    return false;
}

inline std::string json_escape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 2);
    for (unsigned char c : s) {
        switch (c) {
        case '"':  out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b";  break;
        case '\f': out += "\\f";  break;
        case '\n': out += "\\n";  break;
        case '\r': out += "\\r";  break;
        case '\t': out += "\\t";  break;
        default:
            if (c < 0x20) {
                static const char kHex[] = "0123456789abcdef";
                out += "\\u00";
                out.push_back(kHex[(c >> 4) & 0xf]);
                out.push_back(kHex[c & 0xf]);
            } else {
                out.push_back(static_cast<char>(c));
            }
            break;
        }
    }
    return out;
}

inline std::string tsv_sanitize(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        if (c == '\t' || c == '\n' || c == '\r') out.push_back(' ');
        else out.push_back(static_cast<char>(c));
    }
    return out;
}

inline std::string extract_source_line(std::string_view text, uint32_t line_1based) {
    if (text.empty() || line_1based == 0) return {};
    uint32_t cur = 1;
    size_t start = 0;
    while (cur < line_1based) {
        const size_t nl = text.find('\n', start);
        if (nl == std::string_view::npos) return {};
        start = nl + 1;
        ++cur;
    }
    size_t end = text.find('\n', start);
    if (end == std::string_view::npos) end = text.size();
    if (end > start && text[end - 1] == '\r') --end;
    return std::string(text.substr(start, end - start));
}

inline std::string format_human(const Diagnostic& d) {
    std::string out;
    if (!d.path.empty()) {
        out += d.path;
        if (d.line > 0) {
            out += ':' + std::to_string(d.line);
            if (d.col > 0) out += ':' + std::to_string(d.col);
        }
        out += ": ";
    } else if (d.line > 0) {
        out += std::to_string(d.line);
        if (d.col > 0) out += ':' + std::to_string(d.col);
        out += ": ";
    }
    out += severity_name(d.severity);
    if (!d.code.empty()) {
        out += '[';
        out += d.code;
        out += ']';
    }
    out += ": ";
    out += d.message;
    out.push_back('\n');

    if (d.line > 0 && !d.snippet.empty()) {
        const std::string line_str =
            (d.snippet.find('\n') == std::string::npos)
                ? d.snippet
                : extract_source_line(d.snippet, d.line);
        if (!line_str.empty()) {
            const std::string gutter = std::to_string(d.line) + " | ";
            out += gutter + line_str + '\n';
            out.append(std::to_string(d.line).size(), ' ');
            out += " | ";
            const size_t col0 = d.col > 0 ? static_cast<size_t>(d.col - 1) : 0;
            for (size_t i = 0; i < col0 && i < line_str.size(); ++i) {
                out.push_back(line_str[i] == '\t' ? '\t' : ' ');
            }
            const size_t span = std::max<size_t>(1, d.len);
            out.push_back('^');
            if (span > 1) out.append(span - 1, '~');
            out.push_back('\n');
        }
    }
    return out;
}

inline std::string format_json(const Diagnostic& d) {
    std::string out = "{\"severity\":\"";
    out += severity_name(d.severity);
    out += "\",\"code\":\"";
    out += json_escape(d.code);
    out += "\",\"path\":\"";
    out += json_escape(d.path);
    out += "\",\"line\":";
    out += std::to_string(d.line);
    out += ",\"col\":";
    out += std::to_string(d.col);
    out += ",\"message\":\"";
    out += json_escape(d.message);
    out += "\"}\n";
    return out;
}

inline std::string format_tsv(const Diagnostic& d) {
    std::string out = severity_name(d.severity);
    out.push_back('\t');
    out += tsv_sanitize(d.code);
    out.push_back('\t');
    out += tsv_sanitize(d.path);
    out.push_back('\t');
    out += std::to_string(d.line);
    out.push_back('\t');
    out += std::to_string(d.col);
    out.push_back('\t');
    out += tsv_sanitize(d.message);
    out.push_back('\n');
    return out;
}

inline std::string format(const Diagnostic& d, Format fmt) {
    switch (fmt) {
    case Format::Human: return format_human(d);
    case Format::Json:  return format_json(d);
    case Format::Tsv:   return format_tsv(d);
    }
    return format_human(d);
}

}  // namespace ember::diag
