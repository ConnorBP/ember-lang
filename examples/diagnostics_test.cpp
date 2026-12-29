// diagnostics_test.cpp - unit tests for ember::diag unified renderer (GA-DIAG-02).
#include "diagnostics.hpp"

#include <cstdio>
#include <string>

namespace {

int g_fails = 0;
#define CHECK(cond, msg) do { if (!(cond)) { std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, msg); ++g_fails; } } while (0)

}  // namespace

int main() {
    ember::diag::Format fmt = ember::diag::Format::Human;
    CHECK(ember::diag::parse_format("human", fmt) && fmt == ember::diag::Format::Human, "parse human");
    CHECK(ember::diag::parse_format("json", fmt) && fmt == ember::diag::Format::Json, "parse json");
    CHECK(ember::diag::parse_format("tsv", fmt) && fmt == ember::diag::Format::Tsv, "parse tsv");
    CHECK(!ember::diag::parse_format("xml", fmt), "reject unknown format");

    ember::diag::Diagnostic d;
    d.severity = ember::diag::Severity::Error;
    d.code = "E0301";
    d.path = "game.ember";
    d.line = 2;
    d.col = 9;
    d.len = 3;
    d.message = "unknown name \"foo\"";
    d.snippet = "fn main() {\n    let foo = 1;\n}\n";

    const std::string human = ember::diag::format(d, ember::diag::Format::Human);
    CHECK(human.find("game.ember:2:9: error[E0301]: unknown name \"foo\"\n") != std::string::npos, "human header");
    CHECK(human.find("2 |     let foo = 1;\n") != std::string::npos, "human snippet line");
    CHECK(human.find("  |         ^~~\n") != std::string::npos, "human caret underline");

    const std::string json = ember::diag::format(d, ember::diag::Format::Json);
    CHECK(json == "{\"severity\":\"error\",\"code\":\"E0301\",\"path\":\"game.ember\",\"line\":2,\"col\":9,\"message\":\"unknown name \\\"foo\\\"\"}\n",
          "json exact output");

    ember::diag::Diagnostic t = d;
    t.severity = ember::diag::Severity::Warning;
    t.message = "line1\tline2\nend";
    const std::string tsv = ember::diag::format(t, ember::diag::Format::Tsv);
    CHECK(tsv == "warning\tE0301\tgame.ember\t2\t9\tline1 line2 end\n", "tsv sanitized output");

    if (g_fails != 0) {
        std::fprintf(stderr, "diagnostics_test: %d FAILED\n", g_fails);
        return 1;
    }
    std::puts("diagnostics_test: PASS");
    return 0;
}
