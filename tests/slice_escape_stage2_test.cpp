// slice_escape_stage2_test - slice-of-stack-local escape safety Stage 2
// (docs/ROADMAP.md "Slice-of-stack-local escape safety").
//
//   C3  NativeSig::retains: a stack-backed slice (`arr[..]` over a local fixed
//       array) passed to a native registered retains=true is a sema error; the
//       same slice passed to a borrowing/copying native (retains=false, the
//       default) is accepted; a NON-stack slice (global / parameter) is
//       accepted even for a retaining native.
//   C5  script fns: per-param borrow/retain facts (fixpoint over the call
//       graph). Retained param (stored to a global, directly or through any
//       number of hops, or passed to a retaining native) rejects a stack-backed
//       arg at the call site. A merely-returned (borrowed) param does NOT
//       reject at the call; the call RESULT is itself stack-backed, so
//       `let x = id(a[..]); read(x)` is accepted while `return id(a[..])` and
//       `g = id(a[..])` are rejected at the real escape point.
//   Indirect (fn-handle) and cross-module calls cannot see the callee body, so
//       a slice argument is rejected fail-closed.
#include "../src/ast.hpp"
#include "../src/binding_builder.hpp"
#include "../src/globals.hpp"
#include "../src/lexer.hpp"
#include "../src/parser.hpp"
#include "../src/sema.hpp"

#include <cstdio>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

using namespace ember;

static int g_fail = 0;
static void check(bool ok, const std::string& what) {
    std::printf("[%s] %s\n", ok ? "PASS" : "FAIL", what.c_str());
    if (!ok) ++g_fail;
}

static std::unordered_map<std::string, NativeSig> make_natives() {
    std::unordered_map<std::string, NativeSig> n;
    auto u8s = [] { return make_slice(std::make_shared<Type>(make_prim(Prim::U8))); };
    {   // retaining native: stores the slice ptr in a host-side structure
        NativeSig s;
        s.name = "retain_slice";
        s.ret = type_i64();
        s.params.push_back(u8s());
        s.retains = true;
        n[s.name] = s;
    }
    {   // borrowing/copying native (retains defaults to false)
        NativeSig s;
        s.name = "copy_slice";
        s.ret = type_i64();
        s.params.push_back(u8s());
        n[s.name] = s;
    }
    return n;
}

struct Outcome { bool parsed = false; bool ok = false; std::string errors; };

static Outcome run(const std::string& src, const ModuleExportTable* mt = nullptr) {
    Outcome o;
    auto lr = tokenize(src, "<slice_escape_stage2_test>");
    if (!lr.ok) return o;
    auto pr = parse(std::move(lr.toks));
    if (!pr.ok) return o;
    o.parsed = true;
    Program& p = pr.program;
    std::unordered_map<std::string, int> slots;
    int i = 0;
    for (auto& f : p.funcs) { f.slot = i; slots[f.name] = i++; }
    auto layouts = build_struct_layouts(p);
    auto natives = make_natives();
    SemaResult r = sema(p, natives, slots, 0, nullptr, &layouts, mt);
    o.ok = r.ok;
    for (const auto& e : r.errors) o.errors += e.msg + "\n";
    return o;
}

static void expect_ok(const char* name, const std::string& src, const ModuleExportTable* mt = nullptr) {
    Outcome o = run(src, mt);
    check(o.parsed && o.ok, std::string(name) + " accepted" + (o.parsed ? (o.ok ? "" : ": " + o.errors) : ": PARSE FAILED"));
}
static void expect_err(const char* name, const std::string& src, const char* needle = nullptr,
                       const ModuleExportTable* mt = nullptr) {
    Outcome o = run(src, mt);
    bool good = o.parsed && !o.ok && (!needle || o.errors.find(needle) != std::string::npos);
    check(good, std::string(name) + " rejected" + (good ? "" : (o.parsed ? ": got [" + o.errors + "]" : ": PARSE FAILED")));
}

int main() {
    // ---- C3: native retain metadata ----
    expect_err("C3 stack slice -> retaining native",
        "fn f() -> i64 { let a: u8[3]; a[0]=1; return retain_slice(a[..]); }", "retain");
    expect_err("C3 alias of stack slice -> retaining native",
        "fn f() -> i64 { let a: u8[3]; let s: u8[] = a[..]; return retain_slice(s); }", "retain");
    expect_ok("C3 stack slice -> borrowing native",
        "fn f() -> i64 { let a: u8[3]; a[0]=1; return copy_slice(a[..]); }");
    expect_ok("C3 global slice -> retaining native",
        "global g: u8[] = [1,2];\nfn f() -> i64 { return retain_slice(g); }");
    expect_ok("C3 global-array view -> retaining native",
        "global ga: u8[4] = [1,2,3,4];\nfn f() -> i64 { return retain_slice(ga[..]); }");
    expect_ok("C3 slice parameter -> retaining native",
        "fn f(s: u8[]) -> i64 { return retain_slice(s); }");

    // ---- C5: direct global escape ----
    expect_err("C5 direct global store in callee",
        "global g: u8[] = [0];\n"
        "fn keep(s: u8[]) { g = s; }\n"
        "fn f() { let a: u8[2]; keep(a[..]); }", "the callee retains the pointer");
    expect_err("C5 store into global struct field in callee",
        "struct H { d: u8[]; }\nglobal gh: H = H { d: \"\" };\n"
        "fn keep(s: u8[]) { gh.d = s; }\n"
        "fn f() { let a: u8[2]; keep(a[..]); }", "the callee retains the pointer");
    // ---- C5: transitive multi-hop ----
    expect_err("C5 three-hop transitive global store",
        "global g: u8[] = [0];\n"
        "fn h3(s: u8[]) { g = s; }\n"
        "fn h2(s: u8[]) { h3(s); }\n"
        "fn h1(s: u8[]) { h2(s); }\n"
        "fn f() { let a: u8[2]; h1(a[..]); }", "the callee retains the pointer");
    expect_err("C5 transitive via retaining native",
        "fn mid(s: u8[]) -> i64 { return retain_slice(s); }\n"
        "fn f() -> i64 { let a: u8[2]; return mid(a[..]); }", "the callee retains the pointer");
    expect_err("C5 mutual recursion reaching a global store",
        "global g: u8[] = [0];\n"
        "fn ping(s: u8[], n: i64) { if (n > 0) { pong(s, n - 1); } else { g = s; } }\n"
        "fn pong(s: u8[], n: i64) { ping(s, n); }\n"
        "fn f() { let a: u8[2]; ping(a[..], 3); }", "the callee retains the pointer");
    // ---- C5: returned-slice taint ----
    expect_err("C5 return identity(local[..])",
        "fn id(s: u8[]) -> u8[] { return s; }\n"
        "fn f() -> u8[] { let a: u8[2]; return id(a[..]); }", "cannot return a slice/view derived from a stack local");
    expect_err("C5 global = identity(local[..])",
        "global g: u8[] = [0];\n"
        "fn id(s: u8[]) -> u8[] { return s; }\n"
        "fn f() { let a: u8[2]; g = id(a[..]); }", "cannot store a slice/view derived from a stack local in a global");
    expect_err("C5 return via two-hop borrow chain",
        "fn id(s: u8[]) -> u8[] { return s; }\n"
        "fn id2(s: u8[]) -> u8[] { return id(s); }\n"
        "fn f() -> u8[] { let a: u8[2]; let r: u8[] = id2(a[..]); return r; }", "cannot return a slice/view derived from a stack local");
    // ---- C5: valid synchronous patterns (zero regression) ----
    expect_ok("C5 let x = identity(local[..]); sync read",
        "fn id(s: i64[]) -> i64[] { return s; }\n"
        "fn f() -> i64 { let a: i64[2]; a[0]=41; a[1]=1; let r: i64[] = id(a[..]); return r[0] + r[1]; }");
    expect_ok("C5 borrowed param passed on to a pure reader",
        "fn sum(s: i64[]) -> i64 { let mut t: i64 = 0; for (v in s) { t = t + v; } return t; }\n"
        "fn f() -> i64 { let a: i64[2]; a[0]=1; a[1]=2; return sum(a[..]); }");
    expect_ok("C5 global slice -> retaining script fn",
        "global g: u8[] = [0];\nglobal src: u8[] = [1,2,3];\n"
        "fn keep(s: u8[]) { g = s; }\n"
        "fn f() { keep(src); }");
    expect_ok("C5 identity(global slice) returned",
        "global src: u8[] = [1,2,3];\n"
        "fn id(s: u8[]) -> u8[] { return s; }\n"
        "fn f() -> u8[] { return id(src); }");

    // ---- indirect (fn-handle) calls: fail closed ----
    expect_err("indirect fn-handle call with slice arg",
        "fn take(x: u8[]) -> i64 { return 0; }\n"
        "fn f() -> i64 { let a: u8[2]; let h = &take; return h(a[..]); }",
        "the callee's body is not visible");
    // ---- cross-module calls: fail closed ----
    {
        ModuleExport e;
        e.fn_name = "keep"; e.module_id = 7; e.slot = 0;
        e.ret = type_void();
        e.params.push_back(make_slice(std::make_shared<Type>(make_prim(Prim::U8))));
        ModuleExportTable mt;
        mt["lib"].push_back(e);
        expect_err("cross-module call with stack slice arg",
            "link \"lib\";\nfn f() { let a: u8[2]; lib::keep(a[..]); }",
            "the callee's body is not visible", &mt);
    }

    if (g_fail) { std::printf("slice_escape_stage2: %d FAILED\n", g_fail); return 1; }
    std::printf("slice_escape_stage2: all passed\n");
    return 0;
}
