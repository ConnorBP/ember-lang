// Standalone unit test for GA-TOOL-03 LSP framing and AST encoders (src/lsp_framing.hpp).
#include "../src/lsp_framing.hpp"

#include <cstdio>
#include <string>
#include <vector>

static int g_fail = 0;
#define CHECK(cond, msg)                                                       \
    do {                                                                       \
        if (!(cond)) {                                                         \
            std::fprintf(stderr, "FAIL: %s\n", (msg));                         \
            ++g_fail;                                                          \
        }                                                                      \
    } while (0)

int main() {
    using namespace ember;
    using namespace ember::lsp;

    // Frame round-trip across split header, split body, and concatenated messages.
    const std::string m1 = format_message("{\"id\":1}");
    const std::string m2 = format_message("{\"id\":2,\"method\":\"shutdown\"}");
    const std::string stream = m1 + m2;
    FrameReader reader;
    std::vector<std::string> got;
    std::string err;
    CHECK(reader.feed(stream.substr(0, 10), got, &err) && got.empty(), "partial header buffers");
    CHECK(reader.feed(stream.substr(10, 15), got, &err) && got.empty(), "partial body buffers");
    CHECK(reader.feed(stream.substr(25), got, &err), "remaining stream parses");
    CHECK(got.size() == 2 && got[0] == "{\"id\":1}" && got[1] == "{\"id\":2,\"method\":\"shutdown\"}",
          "decodes both concatenated frames verbatim");

    // Reject missing or oversized Content-Length.
    FrameReader bad;
    CHECK(!bad.feed("Content-Type: application/json\r\n\r\n{}", got, &err) && !err.empty(),
          "missing Content-Length rejected");
    FrameReader huge;
    CHECK(!huge.feed("Content-Length: 99999999\r\n\r\n", got, &err) && !err.empty(),
          "oversized Content-Length rejected");

    // AST symbol extraction (skips synthesized backing structs).
    Program prog;
    StructDecl syn; syn.name = "__blist_4"; syn.synthesized = true;
    StructDecl pt; pt.name = "Point"; pt.loc = {2, 1};
    EnumDecl ed; ed.name = "Color"; ed.loc = {5, 1};
    GlobalDecl gd; gd.name = "MAX_N"; gd.is_const = true; gd.loc = {8, 1};
    FuncDecl fd; fd.name = "tick"; fd.ns = "game"; fd.loc = {10, 1};
    prog.structs.push_back(std::move(syn));
    prog.structs.push_back(std::move(pt));
    prog.enums.push_back(std::move(ed));
    prog.globals.push_back(std::move(gd));
    prog.funcs.push_back(std::move(fd));

    const auto syms = extract_document_symbols(prog);
    CHECK(syms.size() == 4, "extracts 4 user symbols and skips synthesized struct");
    CHECK(syms[0].name == "Point" && syms[0].kind == kSymStruct && syms[0].line == 1, "struct symbol 0-based");
    CHECK(syms[1].name == "Color" && syms[1].kind == kSymEnum && syms[1].line == 4, "enum symbol");
    CHECK(syms[2].name == "MAX_N" && syms[2].kind == kSymConstant && syms[2].line == 7, "const global symbol");
    CHECK(syms[3].name == "game::tick" && syms[3].kind == kSymFunction && syms[3].line == 9, "namespaced fn symbol");

    const std::string sj = encode_document_symbols_json(syms);
    CHECK(sj.find("\"name\":\"game::tick\"") != std::string::npos, "symbols JSON contains game::tick");

    const std::string diag = encode_publish_diagnostics("file:///a.ember", {{3, 4, 1, "bad \"token\""}});
    CHECK(diag.find("\"method\":\"textDocument/publishDiagnostics\"") != std::string::npos, "publishDiagnostics method");
    CHECK(diag.find("bad \\\"token\\\"") != std::string::npos, "diagnostic message JSON-escaped");

    if (g_fail != 0) return 1;
    std::printf("lsp_framing_test: PASS\n");
    return 0;
}
