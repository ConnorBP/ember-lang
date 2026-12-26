#!/usr/bin/env python3
"""Fail when a file in tools/page_check is run by no CI job and is not on tools/ci/page_check_exceptions.txt with a reason.

A page check that no job runs goes stale unnoticed (the page changes on purpose, nobody sees the check turn red). A file counts as run
when its name is written on a line of .github/workflows/ci.yml that is not a comment. An exception that is not needed any more (the
file is gone, or a job runs it now) fails too, so the list cannot rot.

usage: check_page_checks_in_ci.py [--workflow FILE] [--exceptions FILE] [--dir DIR]   (the options are for test_check_page_checks_in_ci.sh)
"""
import os, re, subprocess, sys

ROOT = subprocess.check_output(['git', 'rev-parse', '--show-toplevel'], text=True,
                               cwd=os.path.dirname(os.path.abspath(__file__))).strip()


def opt(name, default):
    return sys.argv[sys.argv.index(name) + 1] if name in sys.argv else default


def main():
    workflow = opt('--workflow', os.path.join(ROOT, '.github/workflows/ci.yml'))
    exc_file = opt('--exceptions', os.path.join(ROOT, 'tools/ci/page_check_exceptions.txt'))
    folder = opt('--dir', os.path.join(ROOT, 'tools/page_check'))
    lines = [l for l in open(workflow, encoding='utf-8').read().splitlines() if not l.lstrip().startswith('#')]
    # a trailing comment of a command line does not count either
    text = '\n'.join(re.sub(r'\s#.*$', '', l) for l in lines)
    exceptions = {}
    for l in open(exc_file, encoding='utf-8').read().splitlines():
        l = l.strip()
        if not l or l.startswith('#'):
            continue
        name, _, reason = l.partition(' ')
        if not reason.strip():
            print('exception without a reason: ' + name)
            return 1
        exceptions[name] = reason.strip()
    bad = []
    files = sorted(f for f in os.listdir(folder) if os.path.isfile(os.path.join(folder, f)))
    for f in files:
        run = ('page_check/' + f) in text
        if not run and f not in exceptions:
            bad.append('page check run by no CI job and not on the exceptions list: tools/page_check/' + f)
        if run and f in exceptions:
            bad.append('stale exception (a CI job runs it): ' + f)
    for name in exceptions:
        if name not in files:
            bad.append('stale exception (no such file): ' + name)
    for b in bad:
        print(b)
    if bad:
        return 1
    print('page checks: %d files, %d run by CI, %d on the exceptions list' % (len(files), len(files) - len(exceptions), len(exceptions)))
    return 0


sys.exit(main())
