#!/usr/bin/env python3
"""End-to-end checks for the CLI helpers and Wave-1 fixes in ember_cli / sema_check."""

import json
import os
import subprocess
import sys
import tempfile


def run(cmd, cwd=None):
    return subprocess.run(cmd, cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)


def check(cond, msg):
    if not cond:
        print(f"FAIL: {msg}", file=sys.stderr)
        sys.exit(1)


def main():
    if len(sys.argv) < 3:
        print("usage: cli_helpers_e2e_test.py <ember_cli> <sema_check> [repo_root]", file=sys.stderr)
        return 2
    cli = os.path.abspath(sys.argv[1])
    sema_check = os.path.abspath(sys.argv[2])
    repo = os.path.abspath(sys.argv[3]) if len(sys.argv) >= 4 else os.getcwd()

    with tempfile.TemporaryDirectory(prefix="ember_cli_e2e_") as td:
        # 1. ember natives --json / --md / --include-internal / conflict
        r = run([cli, "natives", "--json"])
        check(r.returncode == 0, f"natives --json rc={r.returncode}: {r.stderr}")
        pub = json.loads(r.stdout)
        check(isinstance(pub, list) and len(pub) > 0, "natives --json empty")
        r_all = run([cli, "natives", "--json", "--include-internal"])
        check(r_all.returncode == 0, f"natives --include-internal rc={r_all.returncode}")
        all_n = json.loads(r_all.stdout)
        check(len(all_n) >= len(pub), "include-internal shrank output")
        r_md = run([cli, "natives", "--md"])
        check(r_md.returncode == 0 and "|" in r_md.stdout, "natives --md missing table")
        r_bad = run([cli, "natives", "--md", "--json"])
        check(r_bad.returncode == 2, f"natives --md --json expected rc=2, got {r_bad.returncode}")

        # 2. --diag-format json|tsv|unknown
        bad_src = os.path.join(td, "bad.ember")
        with open(bad_src, "w", encoding="utf-8") as f:
            f.write("fn main() -> i64 {\n    let x: i64 = \"oops\";\n    return x;\n}\n")
        rj = run([cli, "run", "--diag-format", "json", bad_src])
        check(rj.returncode == 2, f"diag json expected rc=2, got {rj.returncode}")
        jline = next((ln for ln in rj.stderr.splitlines() if ln.strip().startswith("{")), "")
        check(jline != "", f"diag json missing JSON object in stderr: {rj.stderr!r}")
        jobj = json.loads(jline)
        check(jobj.get("severity") == "error" and jobj.get("line", 0) == 2, f"bad diag json: {jobj}")
        rt = run([cli, "run", "--diag-format", "tsv", bad_src])
        check(rt.returncode == 2 and rt.stderr.startswith("error\tsema\t") and "\t2\t" in rt.stderr,
              f"diag tsv bad stderr: {rt.stderr!r}")
        ru = run([cli, "run", "--diag-format", "yaml", bad_src])
        check(ru.returncode == 2, f"diag unknown expected rc=2, got {ru.returncode}")

        # 3. -O0 / -O1 / -O2 speed-only presets & conflict
        bounds_src = os.path.join(repo, "tests", "lang", "valid_bounds_elim_forms.ember")
        if os.path.exists(bounds_src):
            for flag in ("-O0", "-O1", "-O2"):
                ro = run([cli, "run", flag, bounds_src])
                check(ro.returncode == 42, f"{flag} expected rc=42, got {ro.returncode}: {ro.stderr}")
        rcf = run([cli, "run", "-O1", "--passes", "dce", bad_src])
        check(rcf.returncode == 2, f"-O1 --passes expected rc=2, got {rcf.returncode}")

        # 4. Single-file @test discovery (TAP v13), including i64==256 non-zero trap check
        t_pass = os.path.join(td, "tests_pass.ember")
        with open(t_pass, "w", encoding="utf-8") as f:
            f.write(
                "@test fn t_void() {}\n"
                "@test fn t_bool() -> bool { return true; }\n"
                "@test fn t_i64() -> i64 { return 0; }\n"
            )
        rp = run([cli, "test", t_pass])
        check(rp.returncode == 0, f"single-file @test pass rc={rp.returncode}: {rp.stdout} {rp.stderr}")
        check("TAP version 13" in rp.stdout and "1..3" in rp.stdout, f"missing TAP header/plan: {rp.stdout!r}")

        t_fail = os.path.join(td, "tests_fail.ember")
        with open(t_fail, "w", encoding="utf-8") as f:
            f.write(
                "@test fn t_ok() -> bool { return true; }\n"
                "@test fn t_wrap256() -> i64 { return 256; }\n"
                "@test fn t_false() -> bool { return false; }\n"
            )
        rf = run([cli, "test", t_fail])
        check(rf.returncode == 1, f"single-file @test fail expected rc=1, got {rf.returncode}: {rf.stdout}")
        check("not ok 2 - t_wrap256" in rf.stdout, f"t_wrap256 should fail using entry_ret: {rf.stdout!r}")
        check("not ok 3 - t_false" in rf.stdout, f"t_false should fail: {rf.stdout!r}")

        # 5. pipe --debug keeps relative module path
        mod_p = os.path.join(td, "mod.ember")
        cfg_p = os.path.join(td, "pipe.cfg")
        with open(mod_p, "w", encoding="utf-8") as f:
            f.write("fn stage(x: i64) -> i64 {\n    let a: i64[2] = [1, 2];\n    return a[x];\n}\n")
        with open(cfg_p, "w", encoding="utf-8") as f:
            f.write("module m mod.ember\nstage m::stage\ninput 5 1\n")
        rpipe = run([cli, "pipe", "--debug", "pipe.cfg"], cwd=td)
        check(rpipe.returncode != 0, "pipe --debug OOB should trap")
        check("mod.ember:3:" in rpipe.stderr and td not in rpipe.stderr,
              f"pipe --debug should report relative path mod.ember:3:, got: {rpipe.stderr!r}")

        # 6. run --tick deduplicates budget trap message
        loop_p = os.path.join(td, "loop.ember")
        with open(loop_p, "w", encoding="utf-8") as f:
            f.write("@on_tick fn tick() { let mut i: i64 = 0; while (true) { i += 1; } }\nfn main() -> i64 { return 1; }\n")
        rlp = run([cli, "run", "--tick", "--tick-count", "1", "--budget", "5000", loop_p])
        check(rlp.returncode != 0, "budget loop should trap")
        check("budget exceeded (raise with --budget)" in rlp.stderr and "budget exceeded (budget exceeded" not in rlp.stderr,
              f"bad budget trap message: {rlp.stderr!r}")

        # 7. ember live prints without --ffi
        live_p = os.path.join(td, "live_print.ember")
        with open(live_p, "w", encoding="utf-8") as f:
            f.write("@on_tick fn tick() { println(\"live-print-ok\"); }\n")
        rlv = run([cli, "live", live_p, "--tick", "--tick-count", "1"])
        check(rlv.returncode == 0 and "live-print-ok" in rlv.stdout,
              f"live print without --ffi failed rc={rlv.returncode} out={rlv.stdout!r} err={rlv.stderr!r}")

        # 8. empty // flags: --budget= rejected by ember test
        tdir = os.path.join(td, "flagdir")
        os.makedirs(tdir)
        with open(os.path.join(tdir, "valid_empty_budget.ember"), "w", encoding="utf-8") as f:
            f.write("// flags: --budget=\nfn main() -> i64 { return 0; }\n")
        remp = run([cli, "test", tdir])
        check(remp.returncode != 0, f"empty --budget= should fail ember test, got rc=0: {remp.stdout}")

        # 9. sema_check matches ember run for console_free ext_io
        ok_io = os.path.join(td, "ok_print.ember")
        bad_io = os.path.join(td, "bad_read.ember")
        with open(ok_io, "w", encoding="utf-8") as f:
            f.write("fn main() -> i64 { println(\"hi\"); return 0; }\n")
        with open(bad_io, "w", encoding="utf-8") as f:
            f.write("fn main() -> i64 { let _s = read_line(); return 0; }\n")
        rs_ok = run([sema_check, ok_io])
        check(rs_ok.returncode == 0, f"sema_check should accept println, rc={rs_ok.returncode}: {rs_ok.stderr}")
        rs_bad = run([sema_check, bad_io])
        check(rs_bad.returncode != 0, "sema_check should still reject read_line without --ffi")

        # 10. --backend interp / EMBER_BACKEND=interp / invalid --backend (GA-IOS-02)
        interp_src = os.path.join(td, "interp_ok.ember")
        with open(interp_src, "w", encoding="utf-8") as f:
            f.write("fn main() -> i64 { return 19 + 23; }\n")
        ri = run([cli, "--backend", "interp", "run", interp_src])
        check(ri.returncode == 42, f"--backend interp should return 42, got rc={ri.returncode}: {ri.stderr}")
        env = dict(os.environ)
        env["EMBER_BACKEND"] = "interp"
        rie = subprocess.run([cli, "run", interp_src], env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        check(rie.returncode == 42, f"EMBER_BACKEND=interp should return 42, got rc={rie.returncode}: {rie.stderr}")
        rib = run([cli, "--backend", "bogus", "run", interp_src])
        check(rib.returncode == 2, f"--backend bogus should fail with exit 2, got rc={rib.returncode}")

        # 11. --debug POSIX SIGILL crash handler via call_raw ud2 (GA-DIAG-04 follow-up)
        if os.name == "posix" and os.uname().machine in ("x86_64", "AMD64"):
            crash_src = os.path.join(td, "crash_ud2.ember")
            with open(crash_src, "w", encoding="utf-8") as f:
                f.write(
                    "fn main() -> i64 {\n"
                    "    let code: i64 = array_new(1, 0);\n"
                    "    array_push_u8(code, 15);\n"
                    "    array_push_u8(code, 11);\n"
                    "    let p: i64 = make_executable(code);\n"
                    "    return call_raw(p, 0);\n"
                    "}\n"
                )
            rcr = run([cli, "--debug", "--ffi", "run", crash_src])
            check(
                rcr.returncode == 128 + 4 and "ember: CRASH (SIGILL) at pc=0x" in rcr.stderr,
                f"--debug SIGILL crash handler expected rc=132 and CRASH line, got rc={rcr.returncode}: {rcr.stderr}",
            )

        # 12. ember test --debug skips exact `// release-only` fixtures only
        rdir = os.path.join(td, "relonly")
        os.makedirs(rdir)
        with open(os.path.join(rdir, "valid_rel_wrap.ember"), "w", encoding="utf-8") as f:
            f.write("// expect: 0\n// release-only\nfn main() -> i64 { let x: i8 = 127; let y: i8 = x + 1; return 0; }\n")
        with open(os.path.join(rdir, "valid_rel_comment.ember"), "w", encoding="utf-8") as f:
            f.write("// expect: 0\n// release-only prose is not a directive\nfn main() -> i64 { return 0; }\n")
        rdbg = run([cli, "test", "--debug", rdir])
        check(
            rdbg.returncode == 0
            and "valid_rel_wrap.ember # SKIP release-only" in rdbg.stdout
            and "valid_rel_comment.ember # SKIP" not in rdbg.stdout,
            f"ember test --debug release-only handling wrong: rc={rdbg.returncode} out={rdbg.stdout!r}",
        )
        rrel = run([cli, "test", rdir])
        check(
            rrel.returncode == 0 and "# SKIP release-only" not in rrel.stdout,
            f"ember test (release) should not skip release-only: rc={rrel.returncode} out={rrel.stdout!r}",
        )

        # 13. --debug emit-em -> run --load-em reports located trap & callers; release emit-em has no EMDB
        em_src = os.path.join(repo, "tests", "lang", "runtime_trap_debugloc_import.ember")
        if os.path.exists(em_src):
            em_dbg = os.path.join(td, "import_dbg.em")
            em_rel = os.path.join(td, "import_rel.em")
            re_d = run([cli, "--debug", "emit-em", em_src, em_dbg])
            check(re_d.returncode == 0, f"--debug emit-em failed rc={re_d.returncode}: {re_d.stderr}")
            rl_d = run([cli, "--debug", "run", "--load-em", em_dbg])
            check(rl_d.returncode == 70, f"--debug --load-em expected rc=70, got {rl_d.returncode}: {rl_d.stderr}")
            check(
                "debugloc_lib.ember:4:12 in lib_pick:" in rl_d.stderr
                and "(bounds check) [index 5, length 3]" in rl_d.stderr
                and "called from " in rl_d.stderr
                and "runtime_trap_debugloc_import.ember:9:18 in main" in rl_d.stderr,
                f"--debug --load-em missing located trap: {rl_d.stderr!r}",
            )
            re_r = run([cli, "emit-em", em_src, em_rel])
            check(re_r.returncode == 0, f"release emit-em failed rc={re_r.returncode}: {re_r.stderr}")
            with open(em_rel, "rb") as f:
                rel_bytes = f.read()
            check(b"BDME" not in rel_bytes, "release .em unexpectedly contains EMDB magic")

    print("cli_helpers_e2e: PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
