// Header-only @test function discovery and TAP v13 formatter (GA-TOOL-02).
// Ready to wire into `ember test` alongside the legacy `--lang-suite` filename rules.
#pragma once

#include "ast.hpp"

#include <string>
#include <vector>

namespace ember::test_discovery {

struct DiscoveredTest {
    std::string display_name;   // ns::name or name
    int slot = -1;
    Loc loc{};
    const FuncDecl* fn = nullptr;
};

struct TestOutcome {
    std::string name;
    bool ok = false;
    bool skipped = false;
    std::string detail;         // trap message, error, or skip reason
};

inline bool has_test_annotation(const FuncDecl& fn) {
    for (const auto& a : fn.annotations) {
        if (a.name == "test") return true;
    }
    return false;
}

inline bool is_valid_test_return(const FuncDecl& fn) {
    if (!fn.ret) return true;   // implicit void
    if (!fn.ret->struct_name.empty() || fn.ret->is_slice || fn.ret->array_len > 0 || !fn.ret->enum_name.empty()) {
        return false;
    }
    return fn.ret->prim == Prim::Void || fn.ret->prim == Prim::Bool || fn.ret->prim == Prim::I64;
}

// Discovers all @test-annotated functions in declaration order.
// Rejects @test functions with parameters or unsupported return types into `errors`.
inline std::vector<DiscoveredTest> discover_tests(const Program& prog,
                                                  std::vector<std::string>& errors) {
    std::vector<DiscoveredTest> out;
    for (const auto& fn : prog.funcs) {
        if (!has_test_annotation(fn)) continue;
        const std::string qname = fn.ns.empty() ? fn.name : (fn.ns + "::" + fn.name);
        if (!fn.params.empty()) {
            errors.push_back("@test function '" + qname + "' must take no parameters");
            continue;
        }
        if (!is_valid_test_return(fn)) {
            errors.push_back("@test function '" + qname + "' must return void, bool, or i64");
            continue;
        }
        out.push_back(DiscoveredTest{qname, fn.slot, fn.loc, &fn});
    }
    return out;
}

inline std::string sanitize_tap_text(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        if (c == '\r' || c == '\n') out += ' ';
        else out += c;
    }
    return out;
}

inline std::string format_tap(const std::vector<TestOutcome>& outcomes) {
    std::string out = "TAP version 13\n1.." + std::to_string(outcomes.size()) + "\n";
    for (size_t i = 0; i < outcomes.size(); ++i) {
        const auto& r = outcomes[i];
        const std::string idx = std::to_string(i + 1);
        const std::string name = sanitize_tap_text(r.name);
        if (r.skipped) {
            out += "ok " + idx + " - " + name + " # SKIP";
            if (!r.detail.empty()) out += " " + sanitize_tap_text(r.detail);
            out += "\n";
        } else if (r.ok) {
            out += "ok " + idx + " - " + name + "\n";
        } else {
            out += "not ok " + idx + " - " + name + "\n";
            if (!r.detail.empty()) {
                out += "  # " + sanitize_tap_text(r.detail) + "\n";
            }
        }
    }
    return out;
}

}  // namespace ember::test_discovery
