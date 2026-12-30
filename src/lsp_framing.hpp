// Header-only LSP Content-Length framing and AST symbol/diagnostic encoders (GA-TOOL-03).
// Foundation for `ember lsp --profile cli|console|vst3` on top of ember_frontend.
#pragma once

#include "ast.hpp"

#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace ember::lsp {

inline constexpr size_t kMaxMessageBytes = 16u * 1024u * 1024u;

inline std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    static constexpr char kHex[] = "0123456789abcdef";
                    out += "\\u00";
                    out += kHex[(c >> 4) & 0xf];
                    out += kHex[c & 0xf];
                } else {
                    out += char(c);
                }
        }
    }
    return out;
}

inline std::string format_message(const std::string& json_body) {
    return "Content-Length: " + std::to_string(json_body.size()) + "\r\n\r\n" + json_body;
}

// Incremental Content-Length message decoder for stdio pipes.
class FrameReader {
public:
    bool feed(const std::string& chunk, std::vector<std::string>& out, std::string* err = nullptr) {
        if (err) err->clear();
        buf_.append(chunk);
        for (;;) {
            if (!have_len_) {
                const size_t sep = buf_.find("\r\n\r\n");
                if (sep == std::string::npos) {
                    if (buf_.size() > 65536) {
                        if (err) *err = "LSP header exceeded limit";
                        return false;
                    }
                    return true;
                }
                const std::string hdr = buf_.substr(0, sep);
                buf_.erase(0, sep + 4);
                size_t len = 0;
                bool found = false;
                size_t p = 0;
                while (p < hdr.size()) {
                    size_t eol = hdr.find("\r\n", p);
                    if (eol == std::string::npos) eol = hdr.size();
                    const std::string line = hdr.substr(p, eol - p);
                    p = (eol < hdr.size()) ? eol + 2 : hdr.size();
                    const size_t colon = line.find(':');
                    if (colon == std::string::npos) continue;
                    std::string k = line.substr(0, colon);
                    for (char& ch : k) ch = char(std::tolower(static_cast<unsigned char>(ch)));
                    if (k == "content-length") {
                        const char* vs = line.c_str() + colon + 1;
                        while (*vs == ' ' || *vs == '\t') ++vs;
                        if (*vs < '0' || *vs > '9') {
                            if (err) *err = "invalid Content-Length header";
                            return false;
                        }
                        char* end = nullptr;
                        const unsigned long long v = std::strtoull(vs, &end, 10);
                        while (end && (*end == ' ' || *end == '\t')) ++end;
                        if (!end || *end != '\0' || v > kMaxMessageBytes) {
                            if (err) *err = "Content-Length out of range";
                            return false;
                        }
                        len = size_t(v);
                        found = true;
                    }
                }
                if (!found) {
                    if (err) *err = "missing Content-Length header";
                    return false;
                }
                want_len_ = len;
                have_len_ = true;
            }
            if (buf_.size() < want_len_) return true;
            out.push_back(buf_.substr(0, want_len_));
            buf_.erase(0, want_len_);
            have_len_ = false;
            want_len_ = 0;
        }
    }

private:
    std::string buf_;
    bool have_len_ = false;
    size_t want_len_ = 0;
};

// LSP SymbolKind values (subset used by Ember).
enum SymbolKind : int {
    kSymEnum = 10,
    kSymFunction = 12,
    kSymVariable = 13,
    kSymConstant = 14,
    kSymStruct = 23,
};

struct DocumentSymbol {
    std::string name;
    int kind = kSymVariable;
    int line = 0;   // 0-based LSP line
    int col = 0;    // 0-based LSP character
};

inline int to_lsp_idx(uint32_t one_based) { return one_based > 0 ? int(one_based - 1) : 0; }

inline std::vector<DocumentSymbol> extract_document_symbols(const Program& prog) {
    std::vector<DocumentSymbol> out;
    for (const auto& s : prog.structs) {
        if (s.synthesized) continue;
        out.push_back({s.name, kSymStruct, to_lsp_idx(s.loc.line), to_lsp_idx(s.loc.col)});
    }
    for (const auto& e : prog.enums) {
        out.push_back({e.name, kSymEnum, to_lsp_idx(e.loc.line), to_lsp_idx(e.loc.col)});
    }
    for (const auto& g : prog.globals) {
        const std::string qname = g.ns.empty() ? g.name : (g.ns + "::" + g.name);
        out.push_back({qname, g.is_const ? kSymConstant : kSymVariable,
                       to_lsp_idx(g.loc.line), to_lsp_idx(g.loc.col)});
    }
    for (const auto& f : prog.funcs) {
        const std::string qname = f.ns.empty() ? f.name : (f.ns + "::" + f.name);
        out.push_back({qname, kSymFunction, to_lsp_idx(f.loc.line), to_lsp_idx(f.loc.col)});
    }
    return out;
}

inline std::string encode_document_symbols_json(const std::vector<DocumentSymbol>& syms) {
    std::string out = "[";
    for (size_t i = 0; i < syms.size(); ++i) {
        const auto& s = syms[i];
        if (i > 0) out += ',';
        const std::string pos = "{\"line\":" + std::to_string(s.line) +
                                ",\"character\":" + std::to_string(s.col) + "}";
        const std::string rng = "{\"start\":" + pos + ",\"end\":" + pos + "}";
        out += "{\"name\":\"" + json_escape(s.name) + "\",\"kind\":" +
               std::to_string(s.kind) + ",\"range\":" + rng +
               ",\"selectionRange\":" + rng + "}";
    }
    out += "]";
    return out;
}

struct DiagnosticItem {
    int line = 0;       // 0-based
    int col = 0;        // 0-based
    int severity = 1;   // 1 = Error, 2 = Warning
    std::string message;
};

inline std::string encode_publish_diagnostics(const std::string& uri,
                                              const std::vector<DiagnosticItem>& diags) {
    std::string out = "{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/publishDiagnostics\",\"params\":{\"uri\":\"" +
                      json_escape(uri) + "\",\"diagnostics\":[";
    for (size_t i = 0; i < diags.size(); ++i) {
        const auto& d = diags[i];
        if (i > 0) out += ',';
        const std::string pos = "{\"line\":" + std::to_string(d.line) +
                                ",\"character\":" + std::to_string(d.col) + "}";
        out += "{\"range\":{\"start\":" + pos + ",\"end\":" + pos +
               "},\"severity\":" + std::to_string(d.severity) +
               ",\"source\":\"ember\",\"message\":\"" + json_escape(d.message) + "\"}";
    }
    out += "]}}";
    return out;
}

}  // namespace ember::lsp
