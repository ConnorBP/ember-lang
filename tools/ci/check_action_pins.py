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
RUN = re.compile(r'^(?P<ind>\s*)(?:-\s*)?run:\s*(?P<rest>.*)$')
UNTRUSTED = re.compile(r'\$\{\{\s*(?:github\.event\.|github\.head_ref|inputs\.)')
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


def check_shell(name, text):
    """No download of "the latest release", and no input of an event inside the text of a run: block (it goes through env:)."""
    problems = []
    run_ind = None
    for n, line in enumerate(text.splitlines(), 1):
        if '/releases/latest/' in line and not line.lstrip().startswith('#'):
            problems.append('%s:%d: a download of the latest release is not pinned (use a tag and a checksum)' % (name, n))
        if run_ind is not None:
            if line.strip() and len(line) - len(line.lstrip()) <= run_ind:
                run_ind = None
            elif UNTRUSTED.search(line):
                problems.append('%s:%d: an input of the event is written into a shell script (pass it through env:)' % (name, n))
        m = RUN.match(line)
        if m and run_ind is None:
            run_ind = len(m.group('ind')) + (2 if line.lstrip().startswith('-') else 0)
            if UNTRUSTED.search(m.group('rest')):
                problems.append('%s:%d: an input of the event is written into a shell script (pass it through env:)' % (name, n))
    return problems


def check_sanitizer(name, text):
    """A sanitizer build keeps the checks of the code: CMAKE_CXX_FLAGS is given only by sanitizer builds, and the build type's own flags (-O3 -DNDEBUG for
    Release, which CMakeLists.txt picks when none is given; they come after CMAKE_CXX_FLAGS) must then be emptied or the build type must be Debug."""
    problems = []
    lines = text.splitlines()
    i = 0
    while i < len(lines):
        start = i
        cmd = lines[i]
        while cmd.rstrip().endswith('\\') and i + 1 < len(lines):
            i += 1
            cmd = cmd.rstrip()[:-1] + ' ' + lines[i]
        i += 1
        if 'cmake' in cmd and '-DCMAKE_CXX_FLAGS=' in cmd and '-DCMAKE_CXX_FLAGS_RELEASE=' not in cmd and '-DCMAKE_BUILD_TYPE=Debug' not in cmd:
            problems.append('%s:%d: a build with its own CMAKE_CXX_FLAGS (a sanitizer build) still gets the flags of Release (-DNDEBUG): set -DCMAKE_CXX_FLAGS_RELEASE=""' % (name, start + 1))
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
        sh_good = '      - run: |\n          echo "$V"\n        env:\n          V: ${{ inputs.version }}\n      - run: curl https://h/releases/download/v1/x.zip\n'
        sh_bad = ['      - run: |\n          echo "v=${{ inputs.version }}" >> x\n', '        run: echo ${{ github.event.inputs.a }}\n',
                  '        run: |\n          echo "${{ github.head_ref }}"\n', '        run: |\n          curl -sL https://github.com/o/r/releases/latest/download/x.zip\n']
        if check_shell('good', sh_good):
            print('self-test: a safe run block was rejected')
            return 1
        missed = missed + [b for b in sh_bad if not check_shell('bad', b)]
        if missed:
            print('self-test: not caught: ' + ', '.join(m.strip() for m in missed))
            return 1
        san_good = '  cmake -G Ninja \\\n    -DCMAKE_CXX_FLAGS="-O1 -fsanitize=address" \\\n    -DCMAKE_CXX_FLAGS_RELEASE="" \\\n    -B b\n  cmake -B c\n'
        san_bad = '  cmake -G Ninja \\\n    -DCMAKE_CXX_FLAGS="-O1 -fsanitize=address" \\\n    -B b\n'
        if check_sanitizer('good', san_good) or not check_sanitizer('bad', san_bad):
            print('self-test: the sanitizer flag check is wrong')
            return 1
        print('self-test: pinned passes, %d unpinned forms and %d unsafe shell forms caught' % (len(bad), len(sh_bad)))
        return 0
    root = argv[1] if len(argv) > 1 else os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..')
    files = sorted(glob.glob(os.path.join(root, '.github', 'workflows', '*.yml')))
    if not files:
        print('no workflows under ' + root)
        return 1
    problems = []
    for f in files:
        text = open(f, encoding='utf-8').read()
        problems += check_text(os.path.relpath(f, root), text) + check_shell(os.path.relpath(f, root), text) + check_sanitizer(os.path.relpath(f, root), text)
    for p in problems:
        print('::error::' + p)
    print('%d workflow files checked, %d problems' % (len(files), len(problems)))
    return 1 if problems else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
