// Header-only deterministic reference exporter for live NativeSig tables (GA-TOOL-05).
// Emits Markdown tables (`--md`) or JSON (`--json`) ready to wire into `ember natives`.
#pragma once

#include "sema.hpp"

#include <algorithm>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace ember::native_docs {

inline const char* prim_name(Prim p) {
    switch (p) {
        case Prim::Void: return "void";
        case Prim::Bool: return "bool";
        case Prim::I8:   return "i8";
        case Prim::I16:  return "i16";
        case Prim::I32:  return "i32";
        case Prim::I64:  return "i64";
        case Prim::U8:   return "u8";
        case Prim::U16:  return "u16";
        case Prim::U32:  return "u32";
        case Prim::U64:  return "u64";
        case Prim::F32:  return "f32";
        case Prim::F64:  return "f64";
    }
    return "?";
}

inline std::string format_type(const Type& t) {
    if (t.is_slice) {
        return (t.elem ? format_type(*t.elem) : "?") + "[]";
    }
    if (t.array_len > 0) {
        return (t.elem ? format_type(*t.elem) : "?") + "[" + std::to_string(t.array_len) + "]";
    }
    if (!t.enum_name.empty()) return t.enum_name;
    if (!t.struct_name.empty()) return t.struct_name;
    return prim_name(t.prim);
}

inline std::string format_signature(const NativeSig& s) {
    std::string out = s.name + "(";
    for (size_t i = 0; i < s.params.size(); ++i) {
        if (i > 0) out += ", ";
        out += format_type(s.params[i]);
    }
    out += ") -> " + format_type(s.ret);
    return out;
}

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

inline std::string md_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        if (c == '|') out += "\\|";
        else if (c == '\n' || c == '\r') out += ' ';
        else out += c;
    }
    return out;
}

inline std::vector<const NativeSig*> sorted_entries(
    const std::unordered_map<std::string, NativeSig>& natives,
    bool include_internal = false) {
    std::vector<const NativeSig*> out;
    out.reserve(natives.size());
    for (const auto& kv : natives) {
        const std::string& name = kv.second.name.empty() ? kv.first : kv.second.name;
        if (!include_internal && name.rfind("__ember_", 0) == 0) continue;
        out.push_back(&kv.second);
    }
    std::sort(out.begin(), out.end(), [](const NativeSig* a, const NativeSig* b) {
        return a->name < b->name;
    });
    return out;
}

inline std::string render_json(
    const std::unordered_map<std::string, NativeSig>& natives,
    const std::unordered_map<std::string, std::string>* docs = nullptr,
    bool include_internal = false) {
    const auto entries = sorted_entries(natives, include_internal);
    std::string out = "[\n";
    for (size_t i = 0; i < entries.size(); ++i) {
        const NativeSig& s = *entries[i];
        std::string doc;
        if (docs) {
            auto it = docs->find(s.name);
            if (it != docs->end()) doc = it->second;
        }
        out += "  {\"name\":\"" + json_escape(s.name) + "\"";
        out += ",\"sig\":\"" + json_escape(format_signature(s)) + "\"";
        out += ",\"ret\":\"" + json_escape(format_type(s.ret)) + "\"";
        out += ",\"params\":[";
        for (size_t j = 0; j < s.params.size(); ++j) {
            if (j > 0) out += ',';
            out += "\"" + json_escape(format_type(s.params[j])) + "\"";
        }
        out += ']';
        out += ",\"permission\":" + std::to_string(s.permission);
        out += ",\"retains\":" + std::string(s.retains ? "true" : "false");
        out += ",\"slice_readonly\":" + std::string(s.slice_readonly ? "true" : "false");
        out += ",\"slice_written\":" + std::string(s.slice_written ? "true" : "false");
        out += ",\"weak\":" + std::string(s.weak ? "true" : "false");
        out += ",\"doc\":\"" + json_escape(doc) + "\"}";
        if (i + 1 < entries.size()) out += ',';
        out += '\n';
    }
    out += "]\n";
    return out;
}

inline std::string render_markdown(
    const std::unordered_map<std::string, NativeSig>& natives,
    const std::unordered_map<std::string, std::string>* docs = nullptr,
    bool include_internal = false) {
    const auto entries = sorted_entries(natives, include_internal);
    std::string out = "| Native | Signature | Perms | Flags | Summary |\n";
    out += "| --- | --- | --- | --- | --- |\n";
    for (const NativeSig* sp : entries) {
        const NativeSig& s = *sp;
        std::string flags;
        auto add_flag = [&](bool on, const char* lbl) {
            if (!on) return;
            if (!flags.empty()) flags += ",";
            flags += lbl;
        };
        add_flag(s.retains, "retains");
        add_flag(s.slice_readonly, "ro");
        add_flag(s.slice_written, "wr");
        add_flag(s.weak, "weak");
        std::string doc;
        if (docs) {
            auto it = docs->find(s.name);
            if (it != docs->end()) doc = it->second;
        }
        out += "| `" + md_escape(s.name) + "` | `" + md_escape(format_signature(s)) +
               "` | " + std::to_string(s.permission) + " | " + (flags.empty() ? "-" : flags) +
               " | " + md_escape(doc) + " |\n";
    }
    return out;
}

}  // namespace ember::native_docs
