#!/usr/bin/env python3
"""Fail when a workflow step uses an action that is not pinned to a full commit hash.

usage: check_action_pins.py [REPO_ROOT]       checks REPO_ROOT/.github/workflows/*.yml (default: the repository)
       check_action_pins.py --self-test       proves the check catches an unpinned action

Every `uses: owner/name@ref` must have a 40-hex commit hash as ref, followed by a comment with the tag
(`actions/checkout@<hash> # v4`). Local actions (`./...`) and `docker://` images are not checked.
"""
import glob
import os
import re
import sys

USES = re.compile(r'^\s*(?:-\s*)?uses:\s*(?P<ref>\S+)(?P<rest>.*)$')
PINNED = re.compile(r'^[\w.-]+/[\w./-]+@[0-9a-f]{40}$')


def check_text(name, text):
    problems = []
    for n, line in enumerate(text.splitlines(), 1):
        m = USES.match(line)
        if not m:
            continue
        ref = m.group('ref').strip('\'"').replace('\\x40', '@')   # the at sign as a double-quoted YAML text may write it
        if ref.startswith(('./', 'docker://')):
            continue
        if not PINNED.match(ref):
            problems.append('%s:%d: %s is not pinned to a full commit hash' % (name, n, ref))
        elif not re.match(r'\s*#\s*\S', m.group('rest')):
            problems.append('%s:%d: %s has no tag comment' % (name, n, ref))
    return problems


def main(argv):
    if argv[1:] == ['--self-test']:
        good = '      - uses: actions/checkout@11d5960a326750d5838078e36cf38b85af677262 # v4\n'
        bad = ['      - uses: actions/checkout@v4\n', '      - uses: actions/checkout@11d5960\n',
               '        uses: actions/cache/save@main # latest\n', '        uses: "actions/cache/save\\x40v4" # v4\n', '      - uses: actions/checkout@11d5960a326750d5838078e36cf38b85af677262\n']
        if check_text('good', good):
            print('self-test: a pinned action was rejected')
            return 1
        missed = [b for b in bad if not check_text('bad', b)]
        if missed:
            print('self-test: not caught: ' + ', '.join(m.strip() for m in missed))
            return 1
        print('self-test: pinned passes, %d unpinned forms caught' % len(bad))
        return 0
    root = argv[1] if len(argv) > 1 else os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..')
    files = sorted(glob.glob(os.path.join(root, '.github', 'workflows', '*.yml')))
    if not files:
        print('no workflows under ' + root)
        return 1
    problems = []
    for f in files:
        problems += check_text(os.path.relpath(f, root), open(f, encoding='utf-8').read())
    for p in problems:
        print('::error::' + p)
    print('%d workflow files checked, %d problems' % (len(files), len(problems)))
    return 1 if problems else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
