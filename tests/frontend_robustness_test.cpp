// frontend_robustness_test — regression coverage for front-end crash vectors
// reachable from (untrusted) script source. Every case must end in a clean
// success or a clean diagnostic; a crash of this process is the failure mode.
//
//   1. Native-stack exhaustion in sema / lowering: long left-leaning binary
//      chains, f-strings with thousands of parts, cast/index chains — on a
//      normal 8 MB stack AND on a 512 KB worker-thread stack.
//   2. Recursive AST teardown of a 300k-node chain after parse.
//   3. `import "..."` honoured only in code (not inside raw strings / block
//      comments); non-regular files are rejected.
//   4. Per-FUNCTION frame budget (sum of locals), not just per local.
//   5. reload_function restores the old declaration when sema/compile throws.
//   7. Long `else if` chains parse without consuming parser recursion depth.
//   8. Float literals parse independently of the C locale.
#include "../src/ast.hpp"
#include "../src/codegen.hpp"
#include "../src/dispatch_table.hpp"
#include "../src/engine.hpp"
#include "../src/hot_reload.hpp"
#include "../src/import.hpp"
#include "../src/source_map.hpp"
#include "../src/lexer.hpp"
#include "../src/parser.hpp"
#include "../src/lifecycle.hpp"
#include "../src/safety.hpp"
#include "../src/sema.hpp"
#include "ext_string.hpp"

#include <clocale>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#if defined(_WIN32)
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#else
#  include <pthread.h>
#endif

using namespace ember;

static int g_fail = 0;
static void check(bool cond, const std::string& msg) {
    std::printf("[%s] %s\n", cond ? "PASS" : "FAIL", msg.c_str());
    if (!cond) g_fail = 1;
}

// Run `fn` on a fresh thread with the requested stack size.
static void run_with_stack(size_t stack_bytes, const std::function<void()>& fn) {
#if defined(_WIN32)
    struct Box { const std::function<void()>* f; };
    Box box{&fn};
    HANDLE h = CreateThread(nullptr, stack_bytes,
        [](LPVOID p) -> DWORD { (*static_cast<Box*>(p)->f)(); return 0; },
        &box, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
    if (!h) { fn(); return; }
    WaitForSingleObject(h, INFINITE);
    CloseHandle(h);
#else
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, stack_bytes);
    pthread_t th;
    auto tramp = [](void* p) -> void* { (*static_cast<const std::function<void()>*>(p))(); return nullptr; };
    if (pthread_create(&th, &attr, tramp, const_cast<std::function<void()>*>(&fn)) != 0) {
        pthread_attr_destroy(&attr);
        fn();
        return;
    }
    pthread_join(th, nullptr);
    pthread_attr_destroy(&attr);
#endif
}

enum class Outcome { Ok, LexError, ParseError, SemaError, CompileError };
static const char* name_of(Outcome o) {
    switch (o) {
    case Outcome::Ok: return "ok";
    case Outcome::LexError: return "lex-error";
    case Outcome::ParseError: return "parse-error";
    case Outcome::SemaError: return "sema-error";
    case Outcome::CompileError: return "compile-error";
    }
    return "?";
}

// Full front end + code generation (no execution). Any exception escaping
// sema/codegen is a clean diagnostic (DepthLimitExceeded is the documented
// compile-abort signal); a crash is the bug.
static Outcome compile_source(const std::string& src, std::string* diag = nullptr) {
    static const bool trace = (std::getenv("EMBER_ROBUSTNESS_TRACE") != nullptr);
    auto tr = [&](const char* s) { if (trace) { std::fprintf(stderr, "  [trace] %s (len=%zu)\n", s, src.size()); std::fflush(stderr); } };
    tr("tokenize");
    auto lr = tokenize(src, "<robustness>");
    if (!lr.ok) { if (diag) *diag = lr.error; return Outcome::LexError; }
    tr("parse");
    auto pr = parse(std::move(lr.toks));
    if (!pr.ok) { if (diag) *diag = pr.error; return Outcome::ParseError; }
    Program prog = std::move(pr.program);
    std::unordered_map<std::string, int> slots;
    int si = 0;
    for (auto& fn : prog.funcs) { slots[fn.name] = si; fn.slot = si; ++si; }
    std::unordered_map<std::string, NativeSig> natives;
    ext_string::register_natives(natives);
    OpOverloadTable ov;
    ext_string::register_overloads(ov);
    tr("layouts");
    StructLayoutTable layouts = build_struct_layouts(prog);
    prog.string_xor_key = 0;
    try {
        tr("sema");
        auto sr = sema(prog, natives, slots, 0, &ov, &layouts);
        tr("sema_ret");
        if (!sr.ok) {
            if (diag) *diag = sr.errors.empty() ? std::string("?") : sr.errors[0].msg;
            return Outcome::SemaError;
        }
    } catch (const std::exception& e) {
        tr("sema_catch");
        if (diag) *diag = e.what();
        return Outcome::SemaError;
    }
    GlobalsBlock gb; gb.base = 0;
    DispatchTable table(prog.funcs.size());
    CodeGenCtx ctx;
    ctx.globals_base = 0;
    ctx.globals_index = &gb.index;
    ctx.globals_types = &gb.types;
    ctx.dispatch_base = int64_t(table.base());
    ctx.natives = &natives;
    ctx.script_slots = &slots;
    ctx.structs = &layouts;
    try {
        tr("codegen");
        for (auto& fn : prog.funcs) {
            CompiledFn cf = compile_func(fn, ctx);
            if (cf.bytes.empty()) { if (diag) *diag = "empty"; return Outcome::CompileError; }
        }
        tr("codegen_done");
    } catch (const std::exception& e) {
        tr("codegen_catch");
        if (diag) *diag = e.what();
        return Outcome::CompileError;
    }
    tr("ok");
    return Outcome::Ok;
}

static std::string chain(const std::string& head, const std::string& sep_term, int n) {
    std::string s = head;
    s.reserve(head.size() + sep_term.size() * size_t(n));
    for (int i = 0; i < n; ++i) s += sep_term;
    return s;
}

static std::string flat_sum(int terms) {
    return "fn main() -> i64 { return 1" + chain("", "+1", terms - 1) + "; }\n";
}

static void stack_cases(const char* label, size_t stack_bytes, bool expect_legit_ok) {
    struct Case { std::string name; std::string src; bool legit; };
    std::vector<Case> cases;
    cases.push_back({"flat sum 60 terms", flat_sum(60), true});
    cases.push_back({"flat sum 500 terms", flat_sum(500), true});
    cases.push_back({"flat sum 1200 terms", flat_sum(1200), false});
    cases.push_back({"flat sum 3000 terms", flat_sum(3000), true});
    cases.push_back({"flat sum 20000 terms", flat_sum(20000), false});
    cases.push_back({"logical && chain 3000",
        "fn main() -> i64 { let x: i64 = 1; if (x == 1" + chain("", " && x == 1", 2999) +
        ") { return 1; } return 0; }\n", false});
    cases.push_back({"f-string 400 parts",
        "fn main() -> i64 { let x: i64 = 1; let s: string = f\"" + chain("", "{x}", 400) +
        "\"; return 0; }\n", true});
    cases.push_back({"f-string 3000 parts",
        "fn main() -> i64 { let x: i64 = 1; let s: string = f\"" + chain("", "{x}", 3000) +
        "\"; return 0; }\n", false});
    cases.push_back({"cast chain 20000",
        "fn main() -> i64 { return 1" + chain("", " as i64", 20000) + "; }\n", false});
    cases.push_back({"index chain 20000",
        "fn main() -> i64 { let a: i64 = 0; return a" + chain("", "[0]", 20000) + "; }\n", false});
    {
        std::string arms;
        for (int i = 1; i <= 300; ++i)
            arms += " else if (x == " + std::to_string(i) + ") { return " + std::to_string(i % 100) + "; }";
        cases.push_back({"else-if chain 300 arms",
            "fn main() -> i64 { let x: i64 = 7; if (x == 0) { return 0; }" + arms + " else { return 9; } }\n",
            true});
    }
    for (auto& c : cases) {
        Outcome o = Outcome::Ok;
        std::string diag;
        run_with_stack(stack_bytes, [&] { o = compile_source(c.src, &diag); });
        // Reaching this line at all means no crash.
        bool ok = true;
        if (c.legit && expect_legit_ok) ok = (o == Outcome::Ok);
        check(ok, std::string(label) + ": " + c.name + " -> " + name_of(o) +
                  (o == Outcome::Ok ? "" : " (" + diag.substr(0, 90) + ")"));
    }
}

static void test_teardown() {
    // 300k-term chain: parse succeeds; destroying the AST must not recurse
    // once per node (it used to SIGSEGV in free after parse).
    std::string src = flat_sum(300000);
    bool parsed = false;
    run_with_stack(512 * 1024, [&] {
        auto lr = tokenize(src, "<teardown>");
        if (!lr.ok) return;
        auto pr = parse(std::move(lr.toks));
        parsed = pr.ok;
    });  // pr destroyed on the 512 KB thread
    check(parsed, "300k-term chain parses and its AST is destroyed on a 512 KB stack");

    std::string casts = "fn main() -> i64 { return 1" + chain("", " as i64", 200000) + "; }\n";
    run_with_stack(512 * 1024, [&] {
        auto lr = tokenize(casts, "<teardown>");
        if (lr.ok) { auto pr = parse(std::move(lr.toks)); (void)pr; }
    });
    check(true, "200k cast chain AST destroyed on a 512 KB stack");
}

static void test_imports(const std::filesystem::path& dir) {
    namespace fs = std::filesystem;
    fs::create_directories(dir);
    {
        std::ofstream(dir / "secret.txt") << "TOP-SECRET-CONTENT\n";
        std::ofstream(dir / "lib.ember") << "fn lib_fn() -> i64 { return 5; }\n";
    }
    std::unordered_set<std::string> seen;
    // Inside a raw string: must stay literal text.
    std::string raw_src =
        "fn main() -> i64 {\n"
        "    let s: string = string_from_slice(r\"\"\"\n"
        "import \"secret.txt\";\n"
        "\"\"\");\n"
        "    return 0;\n"
        "}\n";
    std::string out = resolve_imports(raw_src, dir.string(), seen);
    check(out.find("TOP-SECRET") == std::string::npos && out.find("import \"secret.txt\";") != std::string::npos,
          "import line inside a raw string is not resolved");

    seen.clear();
    std::string cmt_src = "/* header\nimport \"secret.txt\";\n*/\nimport \"lib.ember\";\nfn main() -> i64 { return lib_fn(); }\n";
    out = resolve_imports(cmt_src, dir.string(), seen);
    check(out.find("TOP-SECRET") == std::string::npos, "import line inside a block comment is not resolved");
    check(out.find("fn lib_fn()") != std::string::npos, "real import after a block comment is still resolved");

    seen.clear();
    std::string fs_src = "fn main() -> i64 { let x: i64 = 1; let s: string = f\"{x}\n"
                         "import \"secret.txt\";\n\"; return 0; }\n";
    out = resolve_imports(fs_src, dir.string(), seen);
    check(out.find("TOP-SECRET") == std::string::npos, "import line inside a multi-line f-string is not resolved");

    // The identifier `elif` ends in 'f': `elif"..."` is NOT an f-string start.
    seen.clear();
    std::string id_src = "// elif\"\nimport \"lib.ember\";\nfn main() -> i64 { return lib_fn(); }\n";
    out = resolve_imports(id_src, dir.string(), seen);
    check(out.find("fn lib_fn()") != std::string::npos, "line comment content does not change lexical state");

    seen.clear();
    bool threw = false;
    try {
        resolve_imports("import \"" + dir.string() + "\";\n", dir.string(), seen);
    } catch (const std::exception& e) {
        threw = std::string(e.what()).find("not a regular file") != std::string::npos;
    }
    check(threw, "importing a directory is rejected (not a regular file)");
#if !defined(_WIN32)
    seen.clear();
    threw = false;
    try {
        resolve_imports("import \"/dev/zero\";\n", dir.string(), seen);
    } catch (const std::exception& e) {
        threw = std::string(e.what()).find("not a regular file") != std::string::npos;
    }
    check(threw, "importing /dev/zero is rejected (not a regular file)");
#endif
    // GA-DIAG-01: the SourceMap maps every inlined line back to its original
    // file and line (nested import, duplicate import, root line after an
    // import, line past EOF) and the text is identical to the map-less overload.
    {
        fs::create_directories(dir / "d");
        std::ofstream(dir / "sm_a.ember") << "// a1\nimport \"d/sm_b.ember\";\n// a3\n";
        std::ofstream(dir / "d" / "sm_b.ember") << "// b1\nimport \"sm_c.ember\";\n// b3\n";
        std::ofstream(dir / "d" / "sm_c.ember") << "// c1\n";
        const std::string root =
            "import \"sm_a.ember\";\n"   // 1
            "fn m() -> i64 { return 1; }\n" // 2
            "import \"sm_a.ember\";\n"   // 3 (duplicate: emits nothing)
            "fn z() -> i64 { return 2; }\n"; // 4
        std::unordered_set<std::string> s1, s2;
        SourceMap sm;
        std::string with_map = resolve_imports(root, dir.string(), s1, &sm, "x/root.ember");
        std::string plain = resolve_imports(root, dir.string(), s2);
        check(with_map == plain, "SourceMap overload returns byte-identical text");
        auto at = [&](uint32_t out) { auto p = sm.map(out); return sm.file_name(p.file) + ":" + std::to_string(p.line); };
        check(at(1) == "x/root.ember:1", "map: begin marker -> importer's import line");
        check(at(2) == "x/sm_a.ember:1", "map: first line of imported file");
        check(at(4) == "x/d/sm_b.ember:1", "map: nested import (a->b) display path");
        check(at(6) == "x/d/sm_c.ember:1", "map: doubly nested import (a->b->c) display path");
        check(at(8) == "x/d/sm_b.ember:3", "map: line after the nested import in b");
        check(at(10) == "x/sm_a.ember:3", "map: line after the nested import in a");
        check(at(12) == "x/root.ember:2", "map: root line after an import");
        check(at(13) == "x/root.ember:4", "map: root line after a duplicate import (emits nothing)");
        check(at(14) == "x/root.ember:5", "map: line past EOF extrapolates from the root file");
        check(sm.format(13, 7) == "x/root.ember:4:7" && sm.format(13, 0) == "x/root.ember:4",
              "format: path:line:col, col omitted when 0");
        // failing import: position of the import statement
        std::unordered_set<std::string> s3; SourceMap sm2; bool t2 = false;
        try { resolve_imports("// c\n\nimport \"nope.ember\";\n", dir.string(), s3, &sm2, "r.ember"); }
        catch (const std::exception& e) { t2 = std::string(e.what()) == "cannot open 'nope.ember'"; }
        check(t2 && sm2.err_file == "r.ember" && sm2.err_line == 3, "failed import records importer file and line");
        // root file exceeding MAX_IMPORT_TOTAL_BYTES (64 MiB) still records file and line
        std::string huge = "// line 1\n// line 2\n";
        huge.append(64u * 1024u * 1024u + 16u, 'x');
        huge += '\n';
        std::unordered_set<std::string> s_huge; SourceMap sm_huge; bool t_huge = false;
        try { resolve_imports(huge, dir.string(), s_huge, &sm_huge, "huge_root.ember"); }
        catch (const std::exception& e) { t_huge = std::string(e.what()).find("64 MiB limit") != std::string::npos; }
        check(t_huge && sm_huge.err_file == "huge_root.ember" && sm_huge.err_line == 3,
              "root file exceeding MAX_IMPORT_TOTAL_BYTES records file and line");
    }
    // One path style and no doubled "import" (the CLI adds "import error: "):
    // a missing import inside an imported file names the display path of the
    // file it was looking for, not an absolute path.
    {
        std::ofstream(dir / "sm_mid.ember") << "// m1\n\nimport \"gone.ember\";\n";
        std::unordered_set<std::string> s4; SourceMap sm3; std::string msg;
        try { resolve_imports("import \"sm_mid.ember\";\n", dir.string(), s4, &sm3, "x/r.ember"); }
        catch (const std::exception& e) { msg = e.what(); }
        check(msg == "cannot open 'x/gone.ember'" && sm3.err_file == "x/sm_mid.ember" && sm3.err_line == 3,
              "missing nested import: display path only, no doubled 'import' (" + msg + ")");
        check(msg.find(dir.string()) == std::string::npos && msg.find("import") == std::string::npos,
              "missing nested import: no absolute path, no 'import' in the text");
    }
    std::error_code ec;
    fs::remove(dir / "sm_mid.ember", ec);
    // Remove exactly the files this test created (no recursive delete), then
    // the now-empty directories.
    for (const char* f : {"secret.txt", "lib.ember", "sm_a.ember"}) fs::remove(dir / f, ec);
    for (const char* f : {"sm_b.ember", "sm_c.ember"}) fs::remove(dir / "d" / f, ec);
    fs::remove(dir / "d", ec);
    fs::remove(dir, ec);
}

static void test_frame_budget() {
    std::string one = "fn main() -> i64 { let a: u8[20000]; a[0] = 1 as u8; return 0; }\n";
    std::string two = "fn main() -> i64 { let a: u8[20000]; let b: u8[20000]; a[0] = 1 as u8; b[0] = 1 as u8; return 0; }\n";
    std::string split = "fn f() -> i64 { let a: u8[20000]; a[0] = 1 as u8; return 0; }\n"
                        "fn main() -> i64 { let b: u8[20000]; b[0] = 1 as u8; return f(); }\n";
    std::string diag;
    check(compile_source(one) == Outcome::Ok, "one 20000-byte local fits the frame budget");
    Outcome o = compile_source(two, &diag);
    check(o == Outcome::SemaError && diag.find("total frame size") != std::string::npos,
          "two 20000-byte locals exceed the per-function frame budget (" + diag.substr(0, 60) + ")");
    check(compile_source(split) == Outcome::Ok, "frame budget is per function, not per program");
}

static int64_t g_trap_sink = 0;
static void test_reload_rollback() {
    auto lr = tokenize("fn f() -> i64 { return 1; }\n", "<reload>");
    auto pr = parse(std::move(lr.toks));
    Program prog = std::move(pr.program);
    std::unordered_map<std::string, int> slots{{"f", 0}};
    prog.funcs[0].slot = 0;
    std::unordered_map<std::string, NativeSig> natives;
    StructLayoutTable layouts = build_struct_layouts(prog);
    prog.string_xor_key = 0;
    bool sema_ok = sema(prog, natives, slots, 0, nullptr, &layouts).ok;
    check(sema_ok, "reload fixture compiles");
    if (!sema_ok) return;
    GlobalsBlock gb; gb.base = int64_t(&g_trap_sink);
    DispatchTable table(prog.funcs.size());
    HotReloadDomain domain;
    CodeGenCtx ctx;
    ctx.globals_base = gb.base;
    ctx.globals_index = &gb.index;
    ctx.globals_types = &gb.types;
    ctx.dispatch_base = int64_t(table.base());
    ctx.natives = &natives;
    ctx.script_slots = &slots;
    ctx.structs = &layouts;
    // A replacement deep enough to make a sema pre-pass throw
    // safety::DepthLimitExceeded (not a SemaError).
    std::string deep = "fn f() -> i64 { return 1" + chain("", " as i64", 6000) + "; }\n";
    ReloadResult rr;
    bool escaped = false;
    try {
        rr = reload_function(deep, prog, table, domain, ctx, natives, nullptr, &layouts);
    } catch (...) {
        escaped = true;
    }
    check(!escaped && !rr.ok && !rr.error.empty(),
          "reload with a too-deep body fails cleanly (" + rr.error.substr(0, 70) + ")");
    bool restored = false;
    if (!prog.funcs.empty() && !prog.funcs[0].body.stmts.empty()) {
        if (auto* ret = dynamic_cast<ReturnStmt*>(prog.funcs[0].body.stmts[0].get())) {
            restored = ret->value && dynamic_cast<IntLit*>(ret->value.get()) != nullptr;
        }
    }
    check(restored, "old declaration restored after a throwing reload");
}

static void test_float_locale() {
    const char* prev = std::setlocale(LC_NUMERIC, nullptr);
    std::string saved = prev ? prev : "C";
    const char* candidates[] = {"de_DE.UTF-8", "de_DE.utf8", "de_DE", "fr_FR.UTF-8", "German_Germany.1252"};
    const char* got = nullptr;
    for (const char* c : candidates) { if ((got = std::setlocale(LC_NUMERIC, c))) break; }
    auto lr = tokenize("let x: f64 = 1.5;", "<locale>");
    double v = 0;
    bool found = false;
    if (lr.ok) for (auto& t : lr.toks) if (t.kind == Tk::FloatLit) { v = t.fvalue; found = true; }
    std::setlocale(LC_NUMERIC, saved.c_str());
    check(found && v == 1.5, std::string("float literal 1.5 lexes as 1.5 under LC_NUMERIC=") + (got ? got : "C (no comma locale available)"));
    auto bad = tokenize("let x: f64 = 1e999;", "<range>");
    check(!bad.ok, "out-of-range float literal is a lex error");
}

static void test_exponent_literals() {
    // an exponent after a fraction is part of the float literal (1.5e3)
    auto lr = tokenize("1.5e3 x", "<exp>");
    check(lr.ok && lr.toks.size() >= 3 && lr.toks[0].kind == Tk::FloatLit && lr.toks[0].fvalue == 1500.0 &&
          lr.toks[0].text == "1.5e3", "1.5e3 lexes as one FloatLit 1500.0");
    check(lr.ok && lr.toks.size() >= 3 && lr.toks[1].kind == Tk::Ident && lr.toks[1].col == lr.toks[0].col + 6,
          "the token after 1.5e3 has the right column");
    auto sg = tokenize("2.5E-3 6.02e+23 1.0e30 1e3 1.5e3f", "<exp2>");
    check(sg.ok && sg.toks.size() >= 6, "signed/capital/f-suffixed exponent forms lex");
    if (sg.ok && sg.toks.size() >= 6) {
        check(sg.toks[0].fvalue == 2.5e-3 && sg.toks[1].fvalue == 6.02e+23 && sg.toks[2].fvalue == 1.0e30 &&
              sg.toks[3].fvalue == 1000.0 && sg.toks[4].fvalue == double(1500.0f) && sg.toks[4].f32_suffix,
              "exponent literal values");
        check(sg.toks[1].col == sg.toks[0].col + 7 && sg.toks[2].col == sg.toks[1].col + 9, "columns advance past signed exponents");
    }
    // an `e` with no digits stays a separate identifier
    auto nx = tokenize("1.5ex", "<exp3>");
    check(nx.ok && nx.toks.size() >= 3 && nx.toks[0].kind == Tk::FloatLit && nx.toks[0].fvalue == 1.5 &&
          nx.toks[1].kind == Tk::Ident && nx.toks[1].text == "ex", "1.5ex is FloatLit 1.5 then Ident ex");
    auto np = tokenize("1.5e+ x", "<exp4>");
    check(np.ok && np.toks.size() >= 4 && np.toks[0].kind == Tk::FloatLit && np.toks[0].fvalue == 1.5 &&
          np.toks[1].kind == Tk::Ident && np.toks[1].text == "e", "1.5e+ leaves the `e` unconsumed");
}

// A scope with more names than one looks through one by one (64) keeps the rules: the inner name hides the outer one, a name of a scope that
// ended is gone, a second declaration is refused.
static void test_many_locals() {
    auto errors_of = [](const std::string& src) {
        auto lr = tokenize(src, "<locals>");
        auto pr = parse(std::move(lr.toks));
        auto slots = assign_script_slots(pr.program);
        std::unordered_map<std::string, NativeSig> natives;
        auto layouts = build_struct_layouts(pr.program);
        return sema(pr.program, natives, slots, 0, nullptr, &layouts).errors;
    };
    auto many = [](const char* type, int from, int to) { std::string s; for (int i = from; i < to; ++i) s += "  let v" + std::to_string(i) + ": " + type + " = 1" + (type[0] == 'f' ? ".0" : "") + ";\n"; return s; };
    // the inner block declares the same names with another type: each use has to find the right one
    const std::string uses = "  { " + many("f64", 0, 200) + " let a: f64 = v3 + v199; }\n  { " + many("f64", 100, 300) + " let a: f64 = v100 + v299; let b: i64 = v99; }\n  let c: i64 = v3 + v199;\n";
    check(errors_of("fn main() {\n" + many("i64", 0, 200) + uses + "}\n").empty(), "200 names hidden by 200 names of inner blocks");
    const auto gone = errors_of("fn main() {\n  { " + many("i64", 0, 200) + "}\n  { " + many("i64", 200, 400) + "  let a: i64 = v7; }\n}\n");
    check(gone.size() == 1 && gone[0].msg.find("v7") != std::string::npos, "a name of a block that ended is unknown in the next one");
    const auto twice = errors_of("fn main() {\n" + many("i64", 0, 200) + "  let v5: i64 = 2;\n  let v200: i64 = 2;\n  let v200: i64 = 2;\n}\n");
    check(twice.size() == 2 && twice[0].msg == "redeclaration of 'v5' in the same scope" && twice[1].msg == "redeclaration of 'v200' in the same scope", "a second declaration among 200");
}

// "Did you mean" has a bound: an author's mistakes all get their hint, a source of thousands of unknown names does not keep the compiler busy for
// seconds. The bound is counted work, so nothing here looks at a clock.
static void test_name_hints() {
    auto errors_of = [](const std::string& src) {
        auto lr = tokenize(src, "<names>");
        auto pr = parse(std::move(lr.toks));
        auto slots = assign_script_slots(pr.program);
        std::unordered_map<std::string, NativeSig> natives;
        auto layouts = build_struct_layouts(pr.program);
        return sema(pr.program, natives, slots, 0, nullptr, &layouts).errors;
    };
    auto source = [](int functions, int mistakes) {
        std::string s;
        for (int i = 0; i < functions; ++i) s += "fn some_long_function_name_" + std::to_string(i) + "() { }\n";
        s += "fn main() {\n";
        for (int i = 0; i < mistakes; ++i) s += "  some_long_function_nam_" + std::to_string(i) + "();\n";
        return s + "}\n";
    };
    auto hinted = [](const std::vector<SemaError>& errs) { size_t n = 0; for (auto& e : errs) n += e.msg.find("did you mean 'some_long_function_name_") != std::string::npos; return n; };
    const auto few = errors_of(source(400, 60));
    check(few.size() == 60 && hinted(few) == 60, "60 mistyped names among 400 functions: every one gets its hint");
    check(few.size() == 60 && few[7].msg.find("did you mean 'some_long_function_name_7'?") != std::string::npos, "and the right one: " + (few.size() > 7 ? few[7].msg : std::string("?")));
    const auto many = errors_of(source(4000, 4000));
    check(many.size() == 4000 && hinted(many) >= 50 && hinted(many) < 1000, "4000 unknown names among 4000 functions: the first " + std::to_string(hinted(many)) + " get a hint, then the search stops");
    const auto mile = errors_of("fn main() { " + std::string(400000, 'x') + "(); cargoo(); }\nfn cargo() { }\n");
    check(mile.size() == 2 && mile[1].msg.find("did you mean 'cargo'?") != std::string::npos, "a name of 400,000 letters costs the next one nothing");
}

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::printf("=== front-end robustness ===\n");
    stack_cases("8MB stack", 8u * 1024u * 1024u, true);
    stack_cases("512KB stack", 512u * 1024u, false);
    test_teardown();
    std::filesystem::path dir = std::filesystem::temp_directory_path() /
        ("ember_import_robustness_" + std::to_string(reinterpret_cast<uintptr_t>(&g_fail) & 0xffffff));
    if (argc > 1) dir = argv[1];
    test_imports(dir);
    test_frame_budget();
    test_reload_rollback();
    test_float_locale();
    test_exponent_literals();
    test_name_hints();
    test_many_locals();
    std::printf("%s\n", g_fail ? "SOME TESTS FAILED" : "ALL PASS");
    return g_fail;
}
