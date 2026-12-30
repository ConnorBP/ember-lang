// ext_io_test.cpp - OS I/O extension sub-registrations, permission gating,
// @realtime rejection, directory listing, and subprocess execution tests.
#include "../src/lexer.hpp"
#include "../src/parser.hpp"
#include "../src/sema.hpp"
#include "../src/codegen.hpp"
#include "../src/dispatch_table.hpp"
#include "../src/engine.hpp"
#include "../src/globals.hpp"
#include "../src/binding_builder.hpp"
#include "ext_array.hpp"
#include "ext_string.hpp"
#include "ext_io.hpp"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

using namespace ember;
namespace fs = std::filesystem;

static int g_pass = 0;
static int g_fail = 0;

static void ck(bool cond, const char* msg) {
    std::printf("[%s] %s\n", cond ? "PASS" : "FAIL", msg);
    if (cond) ++g_pass;
    else ++g_fail;
}

static SemaResult check_sema(const std::string& src,
                             const std::unordered_map<std::string, NativeSig>& natives,
                             uint32_t perms) {
    auto lr = tokenize(src, "<ext_io_test>");
    if (!lr.ok) {
        SemaResult r; r.ok = false;
        r.errors.push_back({"lex: " + lr.error, 1, 1});
        return r;
    }
    auto pr = parse(std::move(lr.toks));
    if (!pr.ok) {
        SemaResult r; r.ok = false;
        r.errors.push_back({"parse: " + pr.error, 1, 1});
        return r;
    }
    Program prog = std::move(pr.program);
    std::unordered_map<std::string, int> slots;
    int si = 0;
    for (auto& fn : prog.funcs) { slots[fn.name] = si; fn.slot = si++; }
    OpOverloadTable ov;
    ext_string::register_overloads(ov);
    auto layouts = build_struct_layouts(prog);
    return sema(prog, natives, slots, perms, &ov, &layouts);
}

static int64_t compile_and_run_i64(const std::string& src,
                                   const std::unordered_map<std::string, NativeSig>& natives,
                                   uint32_t perms,
                                   bool* out_ok = nullptr) {
    if (out_ok) *out_ok = false;
    auto lr = tokenize(src, "<ext_io_run>");
    if (!lr.ok) return -9999;
    auto pr = parse(std::move(lr.toks));
    if (!pr.ok) return -9998;
    Program prog = std::move(pr.program);
    std::unordered_map<std::string, int> slots;
    int si = 0;
    for (auto& fn : prog.funcs) { slots[fn.name] = si; fn.slot = si++; }
    OpOverloadTable ov;
    ext_string::register_overloads(ov);
    auto layouts = build_struct_layouts(prog);
    prog.string_xor_key = 0;
    auto sr = sema(prog, natives, slots, perms, &ov, &layouts);
    if (!sr.ok) {
        for (const auto& e : sr.errors)
            std::printf("  sema err line %u: %s\n", e.line, e.msg.c_str());
        return -9997;
    }

    GlobalsBlock gb;
    gb.base = 0;
    g_globals_for_codegen = &gb;
    DispatchTable table(prog.funcs.size());
    CodeGenCtx ctx;
    ctx.dispatch_base = int64_t(table.base());
    ctx.natives = &natives;
    ctx.script_slots = &slots;
    ctx.structs = &layouts;
    ctx.use_context_reg = true;
    ctx.enable_ir_backend = true;

    std::vector<CompiledFn> fns;
    fns.reserve(prog.funcs.size());
    for (auto& fn : prog.funcs) {
        auto cf = compile_func(fn, ctx);
        if (cf.bytes.empty()) return -9996;
        finalize(cf);
        table.set(fn.slot, cf.entry);
        fns.push_back(std::move(cf));
    }

    context_t rctx{};
    int main_slot = slots.at("main");
    int64_t res = ember_call_void(fns[size_t(main_slot)].entry, &rctx);
    for (auto& cf : fns) free_executable(cf.exec);
    if (out_ok) *out_ok = true;
    return res;
}

static std::string escape_ember_str(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        if (c == '\\') out += "\\\\";
        else if (c == '"') out += "\\\"";
        else out.push_back(c);
    }
    return out;
}

int main() {
    std::printf("=== ext_io_test: OS I/O sub-registrations, permissions & sandbox ===\n");

    // ─── (1) Layer 1: Granular Registration Isolation ───
    std::printf("\n(1) Granular sub-registration isolation\n");
    {
        std::unordered_map<std::string, NativeSig> m_core;
        ext_array::register_natives(m_core);
        ext_string::register_natives(m_core);
        ext_io::register_natives(m_core);

        ck(m_core.count("print") && m_core.count("file_read_bytes") && m_core.count("path_dirname"),
           "register_natives registers console + file + path");
        ck(!m_core.count("dir_open") && !m_core.count("dir_create"),
           "register_natives does NOT expose dir_*");
        ck(!m_core.count("exec") && !m_core.count("spawn") && !m_core.count("proc_wait"),
           "register_natives does NOT expose exec/spawn/proc_*");

        std::unordered_map<std::string, NativeSig> m_dir;
        ext_string::register_natives(m_dir);
        ext_io::register_dir(m_dir);
        ck(m_dir.count("dir_open") && m_dir.count("dir_next") && m_dir.count("dir_close") &&
           m_dir.count("dir_create") && m_dir.count("dir_exists"),
           "register_dir registers all 5 dir_* natives");
        ck(!m_dir.count("exec") && !m_dir.count("spawn") && !m_dir.count("file_read_bytes"),
           "register_dir does not expose file_* or process natives");

        std::unordered_map<std::string, NativeSig> m_exec;
        ext_array::register_natives(m_exec);
        ext_string::register_natives(m_exec);
        ext_io::register_exec(m_exec);
        ck(m_exec.count("exec") && m_exec.count("exec_read_bytes"),
           "register_exec registers exec + exec_read_bytes");
        ck(!m_exec.count("spawn") && !m_exec.count("spawn_detach") &&
           !m_exec.count("proc_status") && !m_exec.count("proc_wait"),
           "register_exec does NOT expose spawn/proc_*");

        std::unordered_map<std::string, NativeSig> m_spawn;
        ext_string::register_natives(m_spawn);
        ext_io::register_spawn(m_spawn);
        ck(m_spawn.count("spawn") && m_spawn.count("spawn_detach") &&
           m_spawn.count("proc_status") && m_spawn.count("proc_wait"),
           "register_spawn registers spawn/spawn_detach/proc_status/proc_wait");
        ck(!m_spawn.count("exec") && !m_spawn.count("dir_open"),
           "register_spawn does not expose exec or dir_open");

        std::unordered_map<std::string, NativeSig> m_all;
        ext_array::register_natives(m_all);
        ext_string::register_natives(m_all);
        ext_io::register_all(m_all);
        struct ExpectedPerm { const char* name; uint32_t perm; };
        const ExpectedPerm expected_perms[] = {
            {"print",            PERM_CONSOLE},
            {"println",          PERM_CONSOLE},
            {"print_i64",        PERM_CONSOLE},
            {"print_f64",        PERM_CONSOLE},
            {"read_line",        PERM_CONSOLE},
            {"file_read_bytes",  PERM_FS_READ},
            {"file_write_bytes", PERM_FS_WRITE},
            {"file_exists",      PERM_FS_READ},
            {"path_exists",      PERM_FS_READ},
            {"path_basename",    PERM_FS_READ},
            {"path_dirname",     PERM_FS_READ},
            {"dir_open",         PERM_FS_READ},
            {"dir_next",         PERM_FS_READ},
            {"dir_close",        PERM_FS_READ},
            {"dir_create",       PERM_FS_WRITE},
            {"dir_exists",       PERM_FS_READ},
            {"exec",             PERM_PROCESS},
            {"exec_read_bytes",  PERM_PROCESS},
            {"spawn",            PERM_PROCESS},
            {"spawn_detach",     PERM_PROCESS},
            {"proc_status",      PERM_PROCESS},
            {"proc_wait",        PERM_PROCESS},
        };
        bool all_present = true;
        bool exact_perms = true;
        for (const auto& ep : expected_perms) {
            auto it = m_all.find(ep.name);
            if (it == m_all.end()) { all_present = false; break; }
            if (it->second.permission != ep.perm) {
                std::fprintf(stderr, "  perm mismatch for %s: got 0x%x, expected 0x%x\n",
                             ep.name, it->second.permission, ep.perm);
                exact_perms = false;
            }
        }
        ck(all_present, "register_all exposes all 22 OS I/O natives");
        ck(exact_perms, "every OS I/O native has its exact fine-grained PERM_* bit");

        std::unordered_map<std::string, NativeSig> m_cf;
        ext_io::register_console(m_cf, /*console_free=*/true);
        ck(m_cf.at("print").permission == 0u &&
           m_cf.at("println").permission == 0u &&
           m_cf.at("print_i64").permission == 0u &&
           m_cf.at("print_f64").permission == 0u &&
           m_cf.at("read_line").permission == PERM_CONSOLE,
           "console_free=true leaves print* ungated while keeping read_line on PERM_CONSOLE");

        // Layer 1 check via sema: unregistered dir_open is unknown function even with PERM_FFI.
        auto sr_unreg = check_sema(
            "fn main() -> i64 { let d = dir_open(string_from_slice(\".\")); dir_close(d); return 0; }\n",
            m_core, PERM_FFI);
        ck(!sr_unreg.ok, "Layer 1: dir_open rejected as unknown when only register_natives() called");
    }

    // ─── (2) Layer 2: Fine-Grained Permission Gating & @realtime Rejection ───
    std::printf("\n(2) Fine-grained permission gating and @realtime rejection\n");
    std::unordered_map<std::string, NativeSig> m_all;
    ext_array::register_natives(m_all);
    ext_string::register_natives(m_all);
    ext_io::register_all(m_all);
    {
        auto has_err = [](const SemaResult& sr, const std::string& needle) {
            for (const auto& e : sr.errors) {
                if (e.msg.find(needle) != std::string::npos) return true;
            }
            return false;
        };

        const char* gated_cases[] = {
            "fn main() -> i64 { return dir_exists(string_from_slice(\".\")); }\n",
            "fn main() -> i64 { return dir_create(string_from_slice(\".\")); }\n",
            "fn main() -> i64 { let d = dir_open(string_from_slice(\".\")); let s = dir_next(d); dir_close(d); return string_length(s); }\n",
            "fn main() -> i64 { return exec(string_from_slice(\"echo hi\"), 0); }\n",
            "fn main() -> i64 { let b = exec_read_bytes(string_from_slice(\"echo hi\")); return array_length(b); }\n",
            "fn main() -> i64 { let p = spawn(string_from_slice(\"echo hi\")); let st = proc_status(p); return st + proc_wait(p); }\n",
            "fn main() -> i64 { return spawn_detach(string_from_slice(\"echo hi\")); }\n",
        };
        bool all_denied_without_ffi = true;
        bool all_allowed_with_ffi = true;
        for (const char* src : gated_cases) {
            if (check_sema(src, m_all, 0).ok) all_denied_without_ffi = false;
            if (!check_sema(src, m_all, PERM_FFI).ok) all_allowed_with_ffi = false;
        }
        ck(all_denied_without_ffi, "Layer 2: all dir_*/exec*/spawn*/proc_* denied with 0 perms");
        ck(all_allowed_with_ffi, "Layer 2: all dir_*/exec*/spawn*/proc_* accepted with PERM_FFI alias");

        // Least-privilege positive/negative matrix per capability bit.
        ck(check_sema("fn main() -> i64 { println(string_from_slice(\"hi\")); let _ = read_line(); return 0; }\n",
                      m_all, PERM_CONSOLE).ok,
           "PERM_CONSOLE grants println and read_line");
        {
            auto sr = check_sema("fn main() -> i64 { return file_exists(string_from_slice(\".\")); }\n",
                                 m_all, PERM_CONSOLE);
            ck(!sr.ok && has_err(sr, "requires PERM_FS_READ permission"),
               "PERM_CONSOLE alone rejects file_exists with PERM_FS_READ");
        }
        ck(check_sema("fn main() -> i64 { let a = file_read_bytes(string_from_slice(\"a\")); "
                      "let b = file_exists(string_from_slice(\"a\")); "
                      "let c = path_exists(string_from_slice(\"a\")); "
                      "let e = path_basename(string_from_slice(\"a/b\")); "
                      "let f = path_dirname(string_from_slice(\"a/b\")); "
                      "let d = dir_open(string_from_slice(\".\")); let g = dir_next(d); dir_close(d); "
                      "return a + b + c + string_length(e) + string_length(f) + string_length(g) + dir_exists(string_from_slice(\".\")); }\n",
                      m_all, PERM_FS_READ).ok,
           "PERM_FS_READ grants file_read_bytes/file_exists/path_*/dir_open/dir_next/dir_close/dir_exists");
        {
            auto sr = check_sema("fn main() -> i64 { return file_write_bytes(string_from_slice(\"a\"), 0); }\n",
                                 m_all, PERM_FS_READ);
            ck(!sr.ok && has_err(sr, "requires PERM_FS_WRITE permission"),
               "PERM_FS_READ alone rejects file_write_bytes with PERM_FS_WRITE");
        }
        {
            auto sr = check_sema("fn main() -> i64 { return dir_create(string_from_slice(\"a\")); }\n",
                                 m_all, PERM_FS_READ);
            ck(!sr.ok && has_err(sr, "requires PERM_FS_WRITE permission"),
               "PERM_FS_READ alone rejects dir_create with PERM_FS_WRITE");
        }
        {
            auto sr = check_sema("fn main() -> i64 { let _ = read_line(); return 0; }\n",
                                 m_all, PERM_FS_READ);
            ck(!sr.ok && has_err(sr, "requires PERM_CONSOLE permission"),
               "PERM_FS_READ alone rejects read_line with PERM_CONSOLE");
        }
        {
            auto sr = check_sema("fn main() -> i64 { return exec(string_from_slice(\"true\"), 0); }\n",
                                 m_all, PERM_FS_READ);
            ck(!sr.ok && has_err(sr, "requires PERM_PROCESS permission"),
               "PERM_FS_READ alone rejects exec with PERM_PROCESS");
        }
        ck(check_sema("fn main() -> i64 { return file_write_bytes(string_from_slice(\"a\"), 0) + "
                      "dir_create(string_from_slice(\"d\")); }\n",
                      m_all, PERM_FS_WRITE).ok,
           "PERM_FS_WRITE grants file_write_bytes and dir_create");
        {
            auto sr = check_sema("fn main() -> i64 { return file_read_bytes(string_from_slice(\"a\")); }\n",
                                 m_all, PERM_FS_WRITE);
            ck(!sr.ok && has_err(sr, "requires PERM_FS_READ permission"),
               "PERM_FS_WRITE alone rejects file_read_bytes with PERM_FS_READ");
        }
        ck(check_sema("fn main() -> i64 { let a = exec(string_from_slice(\"true\"), 0); "
                      "let b = exec_read_bytes(string_from_slice(\"true\")); "
                      "let p = spawn(string_from_slice(\"true\")); let st = proc_status(p); "
                      "let rc = proc_wait(p); return a + b + st + rc + spawn_detach(string_from_slice(\"true\")); }\n",
                      m_all, PERM_PROCESS).ok,
           "PERM_PROCESS grants exec*/spawn*/proc_*");
        {
            auto sr = check_sema("fn main() -> i64 { return file_exists(string_from_slice(\".\")); }\n",
                                 m_all, PERM_PROCESS);
            ck(!sr.ok && has_err(sr, "requires PERM_FS_READ permission"),
               "PERM_PROCESS alone rejects file_exists with PERM_FS_READ");
        }
        {
            auto sr = check_sema("fn main() -> i64 { return file_write_bytes(string_from_slice(\"a\"), 0); }\n",
                                 m_all, PERM_PROCESS);
            ck(!sr.ok && has_err(sr, "requires PERM_FS_WRITE permission"),
               "PERM_PROCESS alone rejects file_write_bytes with PERM_FS_WRITE");
        }

        // console_free=true: print* succeeds with 0 perms while read_line still needs PERM_CONSOLE.
        {
            std::unordered_map<std::string, NativeSig> m_cf;
            ext_string::register_natives(m_cf);
            ext_io::register_console(m_cf, /*console_free=*/true);
            ck(check_sema("fn main() -> i64 { println(string_from_slice(\"ok\")); print_i64(1); print_f64(1.0); return 0; }\n",
                          m_cf, 0u).ok,
               "console_free=true allows print* with 0 perms");
            auto sr = check_sema("fn main() -> i64 { let _ = read_line(); return 0; }\n",
                                 m_cf, 0u);
            ck(!sr.ok && has_err(sr, "requires PERM_CONSOLE permission"),
               "console_free=true still rejects read_line with PERM_CONSOLE under 0 perms");
        }

        // Type safety: dir and proc handles are distinct nominal types (cannot swap).
        auto sr_mismatch = check_sema(
            "fn main() -> i64 { let d = dir_open(string_from_slice(\".\")); return proc_wait(d); }\n",
            m_all, PERM_FFI);
        ck(!sr_mismatch.ok, "handle type safety: dir handle cannot be passed to proc_wait");

        // @realtime rejection even when PERM_FFI is granted.
        const char* rt_cases[] = {
            "@realtime fn main() -> i64 { return dir_exists(string_from_slice(\".\")); }\n",
            "@realtime fn main() -> i64 { return exec(string_from_slice(\"echo hi\"), 0); }\n",
            "@realtime fn main() -> i64 { return spawn_detach(string_from_slice(\"echo hi\")); }\n",
        };
        bool all_rt_rejected = true;
        for (const char* src : rt_cases) {
            if (check_sema(src, m_all, PERM_FFI).ok) all_rt_rejected = false;
        }
        ck(all_rt_rejected, "@realtime rejects dir_*, exec, and spawn_detach even with PERM_FFI");
    }

    // ─── (3) End-to-End Directory Listing (JIT + Direct Edge Cases) ───
    std::printf("\n(3) Directory listing end-to-end\n");
    fs::path tmp_root = fs::temp_directory_path() /
        ("ember_ext_io_test_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::error_code ec;
    fs::remove_all(tmp_root, ec);
    {
        ext_array::reset();
        ext_string::reset();
        ext_io::reset();

        std::string root_esc = escape_ember_str(tmp_root.string());
        std::string sub_esc = escape_ember_str((tmp_root / "sub").string());
        std::string f1_esc = escape_ember_str((tmp_root / "alpha.txt").string());
        std::string f2_esc = escape_ember_str((tmp_root / "beta.txt").string());

        std::string src =
            "fn main() -> i64 {\n"
            "    let root = string_from_slice(\"" + root_esc + "\");\n"
            "    let sub  = string_from_slice(\"" + sub_esc + "\");\n"
            "    let f1   = string_from_slice(\"" + f1_esc + "\");\n"
            "    let f2   = string_from_slice(\"" + f2_esc + "\");\n"
            "    if (dir_exists(root) != 0) { return 10; }\n"
            "    if (dir_create(root) != 1) { return 11; }\n"
            "    if (dir_exists(root) != 1) { return 12; }\n"
            "    if (dir_create(root) != 0) { return 13; }\n"  // already exists
            "    if (dir_create(sub) != 1)  { return 14; }\n"
            "    let buf = array_new(1, 3);\n"
            "    array_set_u8(buf, 0, 65); array_set_u8(buf, 1, 66); array_set_u8(buf, 2, 67);\n"
            "    if (file_write_bytes(f1, buf) != 1) { return 15; }\n"
            "    if (file_write_bytes(f2, buf) != 1) { return 16; }\n"
            "    if (dir_exists(f1) != 0) { return 17; }\n"    // regular file != dir
            "    let d = dir_open(root);\n"
            "    let mut count: i64 = 0;\n"
            "    let mut saw_alpha: i64 = 0;\n"
            "    let mut saw_beta: i64 = 0;\n"
            "    let mut saw_sub: i64 = 0;\n"
            "    let mut saw_dot: i64 = 0;\n"
            "    while (true) {\n"
            "        let name = dir_next(d);\n"
            "        if (string_length(name) == 0) { break; }\n"
            "        count = count + 1;\n"
            "        if (name == string_from_slice(\"alpha.txt\")) { saw_alpha = 1; }\n"
            "        if (name == string_from_slice(\"beta.txt\"))  { saw_beta = 1; }\n"
            "        if (name == string_from_slice(\"sub\"))       { saw_sub = 1; }\n"
            "        if (name == string_from_slice(\".\") || name == string_from_slice(\"..\")) { saw_dot = 1; }\n"
            "    }\n"
            "    dir_close(d);\n"
            "    let after = dir_next(d);\n"
            "    if (string_length(after) != 0) { return 18; }\n"
            "    if (count != 3 || saw_alpha != 1 || saw_beta != 1 || saw_sub != 1 || saw_dot != 0) { return 19; }\n"
            "    return 42;\n"
            "}\n";
        bool ok = false;
        int64_t rc = compile_and_run_i64(src, m_all, PERM_FFI, &ok);
        ck(ok && rc == 42, "dir_create/dir_exists/dir_open/dir_next/dir_close end-to-end (==42)");

        // Direct bad-handle & embedded-NUL path safety checks.
        auto dir_open_fn = reinterpret_cast<int64_t(*)(int64_t)>(m_all.at("dir_open").fn_ptr);
        auto dir_next_fn = reinterpret_cast<int64_t(*)(int64_t)>(m_all.at("dir_next").fn_ptr);
        auto dir_close_fn = reinterpret_cast<void(*)(int64_t)>(m_all.at("dir_close").fn_ptr);
        auto dir_exists_fn = reinterpret_cast<int64_t(*)(int64_t)>(m_all.at("dir_exists").fn_ptr);

        int64_t nul_h = ext_string::alloc(std::string("foo\0bar", 7));
        ck(dir_open_fn(0) == 0 && dir_open_fn(nul_h) == 0, "dir_open rejects invalid handle and embedded NUL");
        ck(dir_exists_fn(0) == 0 && dir_exists_fn(nul_h) == 0, "dir_exists rejects invalid handle and embedded NUL");
        int64_t bad_next = dir_next_fn(99999);
        const std::string* bad_s = ext_string::slot(bad_next);
        ck(bad_s && bad_s->empty(), "dir_next on invalid handle returns empty string safely");
        dir_close_fn(99999);  // must not crash
        int64_t live_d = dir_open_fn(ext_string::alloc(tmp_root.string()));
        ck(live_d > 0, "dir_open returns 1-based handle");
        ext_io::reset();
        int64_t post_reset = dir_next_fn(live_d);
        const std::string* pr_s = ext_string::slot(post_reset);
        ck(pr_s && pr_s->empty(), "ext_io::reset() invalidates open dir handles");
    }

    // ─── (4) End-to-End Subprocess Execution (exec, exec_to_string, spawn, proc_*) ───
    std::printf("\n(4) Subprocess execution end-to-end\n");
    {
        ext_array::reset();
        ext_string::reset();
        ext_io::reset();

#if defined(_WIN32)
        const std::string cmd_echo = "echo ember_io_ok";
        const std::string cmd_exit7 = "exit /b 7";
        const std::string cmd_exit3 = "exit /b 3";
        std::string marker_path = (tmp_root / "detached_marker.txt").string();
        const std::string cmd_detach = "echo ok > \"" + marker_path + "\"";
#else
        const std::string cmd_echo = "printf ember_io_ok";
        const std::string cmd_exit7 = "exit 7";
        const std::string cmd_exit3 = "exit 3";
        std::string marker_path = (tmp_root / "detached_marker.txt").string();
        const std::string cmd_detach = "printf ok > '" + marker_path + "'";
#endif
        std::string src =
            "fn main() -> i64 {\n"
            "    let buf = array_new(1, 64);\n"
            "    let ec0 = exec(string_from_slice(\"" + escape_ember_str(cmd_echo) + "\"), buf);\n"
            "    if (ec0 != 0) { return 20; }\n"
            "    // Verify captured stdout starts with 'e' (101), 'm' (109), 'b' (98)\n"
            "    if (array_get_u8(buf, 0) != 101 || array_get_u8(buf, 1) != 109 || array_get_u8(buf, 2) != 98) { return 21; }\n"
            "    let ec7 = exec(string_from_slice(\"" + escape_ember_str(cmd_exit7) + "\"), 0);\n"
            "    if (ec7 != 7) { return 22; }\n"
            "    let cap = exec_read_bytes(string_from_slice(\"" + escape_ember_str(cmd_echo) + "\"));\n"
            "    if (array_length(cap) < 11 || array_get_u8(cap, 0) != 101 || array_get_u8(cap, 10) != 107) { return 23; }\n"
            "    let p = spawn(string_from_slice(\"" + escape_ember_str(cmd_exit3) + "\"));\n"
            "    let rc1 = proc_wait(p);\n"
            "    if (rc1 != 3) { return 24; }\n"
            "    if (proc_status(p) != 1) { return 25; }\n"
            "    if (proc_wait(p) != 3) { return 26; }\n"  // idempotent cached exit code
            "    let det = spawn_detach(string_from_slice(\"" + escape_ember_str(cmd_detach) + "\"));\n"
            "    if (det != 1) { return 27; }\n"
            "    return 77;\n"
            "}\n";
        bool ok = false;
        int64_t rc = compile_and_run_i64(src, m_all, PERM_FFI, &ok);
        ck(ok && rc == 77, "exec/exec_read_bytes/spawn/proc_status/proc_wait/spawn_detach end-to-end (==77)");

        // Poll briefly for detached child to create marker file (up to 2s).
        bool marker_appeared = false;
        for (int attempt = 0; attempt < 100; ++attempt) {
            if (fs::exists(marker_path, ec)) { marker_appeared = true; break; }
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        ck(marker_appeared, "spawn_detach child executed and created marker file");

        // Direct bad-handle & embedded-NUL safety checks for process natives.
        auto exec_fn = reinterpret_cast<int64_t(*)(int64_t, int64_t)>(m_all.at("exec").fn_ptr);
        auto spawn_fn = reinterpret_cast<int64_t(*)(int64_t)>(m_all.at("spawn").fn_ptr);
        auto status_fn = reinterpret_cast<int64_t(*)(int64_t)>(m_all.at("proc_status").fn_ptr);
        auto wait_fn = reinterpret_cast<int64_t(*)(int64_t)>(m_all.at("proc_wait").fn_ptr);
        int64_t nul_cmd = ext_string::alloc(std::string("echo\0bad", 8));
        ck(exec_fn(0, 0) == -1 && exec_fn(nul_cmd, 0) == -1, "exec rejects bad handle and embedded NUL");
        ck(exec_fn(ext_string::alloc(cmd_echo), 99999) == -1, "exec rejects invalid stdout array handle");
        ck(spawn_fn(0) == 0 && spawn_fn(nul_cmd) == 0, "spawn rejects bad handle and embedded NUL");
        ck(status_fn(0) == -1 && status_fn(99999) == -1, "proc_status returns -1 on invalid handles");
        ck(wait_fn(0) == -1 && wait_fn(99999) == -1, "proc_wait returns -1 on invalid handles");

        ext_io::reset();
        ext_array::reset();
        ext_string::reset();
    }

    fs::remove_all(tmp_root, ec);

    std::printf("\n=== ext_io_test: %d passed, %d failed ===\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
