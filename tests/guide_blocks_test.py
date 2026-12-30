#!/usr/bin/env python3
"""Run the code blocks of the first guide page and of the README.

usage: guide_blocks_test.py EMBER_CLI REPO [--break]

* docs/guide/01-getting-started.md: every ```ember block is saved and run with
  `ember run` (no flags). It must exit 0. If a ```text block follows with a
  first line `$ ember run NAME.ember`, the rest of that block must equal the
  standard output exactly.
* README.md: every ```rs block must compile and run (exit code neither 2, a
  compile error, nor 70, a trap); the README example returns a computed value.
* --break: a control. It damages the first guide block on purpose (`println` ->
  `printlnx`) and passes (exit 0) only when that exact block fails to compile
  with `printlnx` in stderr while every other block still passes; missing CLI,
  crashes, or other failures exit non-zero.
"""
import os, re, shutil, subprocess, sys, tempfile

def blocks(text):
    out, i, lines = [], 0, text.split("\n")
    while i < len(lines):
        m = re.match(r"^```(\w+)\s*$", lines[i])
        if m:
            j = i + 1
            while j < len(lines) and lines[j].strip() != "```":
                j += 1
            out.append((m.group(1), "\n".join(lines[i + 1:j]) + "\n", i + 1))
            i = j
        i += 1
    return out

def run(cli, src, tmp, name):
    path = os.path.join(tmp, name)
    with open(path, "w") as f:
        f.write(src)
    p = subprocess.run([cli, "run", path], capture_output=True, text=True, timeout=60, cwd=tmp)
    return p

def main():
    cli, repo = sys.argv[1], sys.argv[2]
    do_break = "--break" in sys.argv
    tmp = tempfile.mkdtemp(prefix="guide_blocks.")
    try:
        return _run_checks(cli, repo, do_break, tmp)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)

def _run_checks(cli, repo, do_break, tmp):
    fails = 0
    broken_caught = False
    if not os.path.isfile(cli):
        print("FAIL: CLI path not found: %s" % cli)
        return 1
    page = open(os.path.join(repo, "docs/guide/01-getting-started.md")).read()
    bl = blocks(page)
    n_run = 0
    for k, (lang, src, line) in enumerate(bl):
        if lang != "ember":
            continue
        is_broken_target = do_break and n_run == 0
        if is_broken_target:
            damaged = src.replace("println(", "printlnx(", 1)
            if damaged == src:
                print("FAIL: --break could not find println( in first guide block at line %d" % line)
                fails += 1
            src = damaged
        n_run += 1
        want, name = None, "block%d.ember" % n_run
        if k + 1 < len(bl) and bl[k + 1][0] == "text":
            t = bl[k + 1][1].split("\n")
            m = re.match(r"^\$ ember run (\S+\.ember)$", t[0])
            if m:
                name = m.group(1)
                want = "\n".join(t[1:]).rstrip("\n") + "\n"
        p = run(cli, src, tmp, name)
        if is_broken_target:
            ok = p.returncode != 0 and "printlnx" in (p.stderr + p.stdout)
            broken_caught = ok
            print("%s broken control block at line %d (%s)" % ("ok  " if ok else "FAIL", line, name))
            if not ok:
                fails += 1
                print("  expected printlnx compile error; rc=%d stdout=%r stderr=%s" % (p.returncode, p.stdout, p.stderr[:200]))
            continue
        ok = p.returncode == 0 and (want is None or p.stdout == want)
        print("%s guide block at line %d (%s)" % ("ok  " if ok else "FAIL", line, name))
        if not ok:
            fails += 1
            print("  rc=%d stdout=%r want=%r stderr=%s" % (p.returncode, p.stdout, want, p.stderr[:200]))
    if n_run < 3:
        print("FAIL: expected at least 3 ember blocks in the guide page, found %d" % n_run)
        fails += 1
    if do_break and not broken_caught:
        fails += 1
    if not do_break:
        readme = open(os.path.join(repo, "README.md")).read()
        n_rs = 0
        for lang, src, line in blocks(readme):
            if lang != "rs":
                continue
            n_rs += 1
            p = run(cli, src, tmp, "readme%d.ember" % n_rs)
            ok = p.returncode >= 0 and p.returncode not in (2, 70)   # < 0: killed by a signal
            print("%s README block at line %d (rc=%d)" % ("ok  " if ok else "FAIL", line, p.returncode))
            if not ok:
                fails += 1
                print("  " + p.stderr[:300])
        if n_rs < 1:
            print("FAIL: no ```rs block in the README")
            fails += 1
    print("guide_blocks_test: %s" % ("FAIL" if fails else "PASS"))
    return 1 if fails else 0

sys.exit(main())
