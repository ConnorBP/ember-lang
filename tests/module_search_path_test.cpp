// Bare-name `link "foo";` module search path (ROADMAP Tier 6 / TODO #4).
// Unit: ember::ModuleSearchPath name vetting + ordered lookup + cycle guard.
// E2E: `ember_cli run x.ember --module-path DIR --allow-unsigned-em` (argv[1] = ember_cli).
#include "../src/module_search_path.hpp"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <sys/wait.h>
#include <unistd.h>

namespace fs = std::filesystem;
static int g_fail = 0;
static void check(bool ok, const std::string& w) {
    std::printf("[%s] %s\n", ok ? "PASS" : "FAIL", w.c_str());
    if (!ok) ++g_fail;
}
static void write(const fs::path& p, const std::string& s) { std::ofstream(p) << s; }

static int run(const std::string& cmd, std::string* out = nullptr) {
    std::string full = cmd + " 2>&1";
    FILE* f = popen(full.c_str(), "r");
    if (!f) return -1;
    char buf[512]; std::string o;
    while (std::fgets(buf, sizeof buf, f)) o += buf;
    int st = pclose(f);
    if (out) *out = o;
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

int main(int argc, char** argv) {
    if (argc < 2) { std::fprintf(stderr, "usage: %s ember_cli\n", argv[0]); return 2; }
    const std::string cli = argv[1];
    fs::path root = fs::temp_directory_path() / ("msp_" + std::to_string(getpid()));
    fs::remove_all(root);
    fs::create_directories(root / "a"); fs::create_directories(root / "b");
    fs::create_directories(root / "outside");
    write(root / "a" / "foo.em", "x"); write(root / "b" / "foo.em", "y"); write(root / "b" / "bar.em", "z");
    write(root / "outside" / "evil.em", "e");

    // ---- unit ----
    ember::ModuleSearchPath sp;
    std::string out, err;
    check(!sp.resolve("foo", out, &err) && err.find("no module path") != std::string::npos,
          "no path configured: clean error");
    sp.add_module_path((root / "a").string());
    sp.add_module_path((root / "b").string());
    check(sp.module_paths().size() == 2, "module_paths() getter");
    check(sp.resolve("foo", out, &err) && fs::path(out).parent_path().filename() == "a", "first dir wins (precedence)");
    check(sp.resolve("bar", out, &err) && fs::path(out).parent_path().filename() == "b", "falls through to second dir");
    check(!sp.resolve("nope", out, &err) && err.find("not found") != std::string::npos, "missing module: clean error");
    const char* bad[] = {"../evil", "a/b", "a\\b", "C:foo", "..", ".", "", "foo.em", "fo o", "/etc/passwd",
                         "outside/evil"};
    for (const char* b : bad)
        check(!sp.resolve(b, out, &err), std::string("rejected: '") + b + "'");
    check(!sp.resolve(std::string("foo\0x", 5), out, &err), "rejected: embedded NUL");
    check(!sp.resolve(std::string(200, 'a'), out, &err), "rejected: overlong name");
    {
        ember::ModuleSearchPath::Guard g1(sp, "foo");
        ember::ModuleSearchPath::Guard g2(sp, "foo");
        check(g1.ok() && !g2.ok(), "cycle guard detects re-entry");
        check(!sp.resolve("foo", out, &err) && err.find("circular") != std::string::npos, "resolve refuses in-progress name");
    }
    check(sp.resolve("foo", out, &err), "guard released after scope");
    // symlink escaping the dir must be refused
    std::error_code ec;
    fs::create_symlink(root / "outside" / "evil.em", root / "a" / "evil.em", ec);
    if (!ec) check(!sp.resolve("evil", out, &err), "symlink escaping search dir refused");
    sp.clear_module_paths();
    check(sp.module_paths().empty(), "clear_module_paths()");

    // ---- e2e via ember_cli ----
    write(root / "a" / "src_foo.ember", "fn f(x: i64) -> i64 { return x + 1; }\n");
    write(root / "b" / "src_foo.ember", "fn f(x: i64) -> i64 { return x + 2; }\n");
    std::string o;
    int rc1 = run("'" + cli + "' emit-em '" + (root/"a"/"src_foo.ember").string() + "' '" + (root/"a"/"foo.em").string() + "'", &o);
    int rc2 = run("'" + cli + "' emit-em '" + (root/"b"/"src_foo.ember").string() + "' '" + (root/"b"/"foo.em").string() + "'", &o);
    check(rc1 == 0 && rc2 == 0, "emit-em fixtures");
    write(root / "user.ember", "link \"foo\" as foo;\nfn main() -> i64 { return foo::f(10); }\n");
    auto cmd = [&](const std::string& extra) {
        return "'" + cli + "' run '" + (root / "user.ember").string() + "' " + extra;
    };
    const std::string A = "--module-path '" + (root/"a").string() + "'", B = "--module-path '" + (root/"b").string() + "'";
    check(run(cmd(A + " --allow-unsigned-em"), &o) == 11, "CLI: bare link resolved from --module-path (rc 11)");
    check(run(cmd(B + " " + A + " --allow-unsigned-em"), &o) == 12, "CLI: first --module-path takes precedence (rc 12)");
    check(run(cmd(A + " --allow-unsigned-em --module-path /nonexistent_zzz"), &o) == 11, "CLI: nonexistent extra dir ignored");
    check(run(cmd(A), &o) == 2 && o.find("--allow-unsigned-em") != std::string::npos,
          ".em policy still enforced (unsigned refused by default)");
    check(run(cmd("--module-path '" + (root/"outside").string() + "' --allow-unsigned-em"), &o) == 2 &&
          o.find("not found") != std::string::npos, "CLI: missing module -> clean error rc 2");
    write(root / "trav.ember", "link \"../outside/evil\" as e;\nfn main() -> i64 { return 0; }\n");
    check(run("'" + cli + "' run '" + (root/"trav.ember").string() + "' " + A + " --allow-unsigned-em", &o) == 2 &&
          o.find("rejected") != std::string::npos, "CLI: traversal bare name rejected");
    write(root / "file.ember", "link \"foo.em\" as foo;\nfn main() -> i64 { return foo::f(10); }\n");
    check(run("'" + cli + "' run '" + (root/"file.ember").string() + "' " + A + " --allow-unsigned-em", &o) == 2,
          "CLI: file-form link unaffected by --module-path (still script-dir relative)");

    fs::remove_all(root);
    std::printf("%s (%d failures)\n", g_fail ? "FAILED" : "ALL PASSED", g_fail);
    return g_fail ? 1 : 0;
}
