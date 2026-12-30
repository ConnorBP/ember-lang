// Standalone unit test for GA-TOOL-02 @test discovery and TAP v13 formatting.
#include "../src/test_discovery.hpp"

#include <cstdio>
#include <memory>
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
    using namespace ember::test_discovery;

    Program prog;

    // Plain helper (ignored)
    {
        FuncDecl f;
        f.name = "helper";
        f.ret = std::make_shared<Type>(make_prim(Prim::I64));
        prog.funcs.push_back(std::move(f));
    }
    // Valid top-level @test fn () -> void
    {
        FuncDecl f;
        f.name = "smoke_add";
        f.slot = 3;
        f.ret = std::make_shared<Type>(make_prim(Prim::Void));
        Annotation a; a.name = "test";
        f.annotations.push_back(a);
        prog.funcs.push_back(std::move(f));
    }
    // Valid namespaced @test fn () -> bool
    {
        FuncDecl f;
        f.name = "checks_ok";
        f.ns = "math";
        f.slot = 4;
        f.ret = std::make_shared<Type>(make_prim(Prim::Bool));
        Annotation a; a.name = "test";
        f.annotations.push_back(a);
        prog.funcs.push_back(std::move(f));
    }
    // Invalid @test fn with parameter
    {
        FuncDecl f;
        f.name = "bad_param";
        f.ret = std::make_shared<Type>(make_prim(Prim::Void));
        Param p; p.name = "x"; p.ty = std::make_shared<Type>(make_prim(Prim::I64));
        f.params.push_back(p);
        Annotation a; a.name = "test";
        f.annotations.push_back(a);
        prog.funcs.push_back(std::move(f));
    }
    // Invalid @test fn returning struct
    {
        FuncDecl f;
        f.name = "bad_ret";
        Type t; t.prim = Prim::Void; t.struct_name = "Pair";
        f.ret = std::make_shared<Type>(t);
        Annotation a; a.name = "test";
        f.annotations.push_back(a);
        prog.funcs.push_back(std::move(f));
    }

    std::vector<std::string> errors;
    const auto found = discover_tests(prog, errors);
    CHECK(found.size() == 2, "discovers exactly 2 valid @test functions");
    CHECK(found[0].display_name == "smoke_add" && found[0].slot == 3, "preserves top-level name and slot");
    CHECK(found[1].display_name == "math::checks_ok" && found[1].slot == 4, "qualifies namespaced test name");
    CHECK(errors.size() == 2, "reports both invalid @test signatures");
    CHECK(errors[0].find("no parameters") != std::string::npos, "parameter error mentions no parameters");
    CHECK(errors[1].find("void, bool, or i64") != std::string::npos, "return error lists valid types");

    const std::string tap = format_tap({
        {"smoke_add", true, false, ""},
        {"math::checks_ok", false, false, "assert failed\nline 12"},
        {"slow_case", true, true, "needs hardware"},
    });
    CHECK(tap.find("TAP version 13\n1..3\n") == 0, "TAP header and plan");
    CHECK(tap.find("ok 1 - smoke_add\n") != std::string::npos, "TAP pass line");
    CHECK(tap.find("not ok 2 - math::checks_ok\n  # assert failed line 12\n") != std::string::npos,
          "TAP fail line with sanitized diagnostic");
    CHECK(tap.find("ok 3 - slow_case # SKIP needs hardware\n") != std::string::npos, "TAP skip line");

    if (g_fail != 0) return 1;
    std::printf("test_discovery_test: PASS\n");
    return 0;
}
