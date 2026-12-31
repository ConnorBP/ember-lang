#!/usr/bin/env python3
"""Fail when a tracked file holds an absolute path of somebody's own computer.

usage: check_local_paths.py [REPO_ROOT]       checks every tracked file (default: the repository), old lines too
       check_local_paths.py --self-test       proves the check finds such paths and leaves the others alone

Looked for: a home folder under /home/ or /Users/ or C:\\Users\\ with a real name in it, and the temporary folders of coding agents. Relative paths
are fine everywhere. So are the names that stand for anybody (user, me, you, name) and those of systems (runner, ark, web_user). The built web modules
hold their WebAssembly as base64 text: it is decoded and looked at too.
"""
import base64
import os
import re
import subprocess
import sys

ANYBODY = rb'(?!(?:web_user|ark|runner|user|username|me|you|name|yourname|dev)\b)'
PATH = re.compile(rb'(?:(?<![\w.])/home/' + ANYBODY + rb'[a-z][\w-]*|(?<![\w.])/Users/' + ANYBODY + rb'\w+|\b[A-Z]:[\\/]+Users[\\/]+' + ANYBODY
                  + rb'\w+|(?<![\w.])/tmp/[c]laude-)[\w./\\-]{0,70}')
BASE64 = re.compile(rb'[A-Za-z0-9+/]{4000,}={0,2}')


def check_bytes(name, data):
    def line(m):
        return data.count(b'\n', 0, m.start()) + 1
    found = [f'{name}:{line(m)}: {m[0].decode("latin1")}' for m in PATH.finditer(data)]
    if name.endswith('.js') and len(data) > 1000000:
        for b in BASE64.finditer(data):
            inside = base64.b64decode(b[0][:len(b[0]) // 4 * 4])
            found += [f'{name} (inside the module): {m[0].decode("latin1")}' for m in PATH.finditer(inside)]
    return found


def self_test():
    # put together from parts, so that this file does not hold what it looks for
    home, mac, win, tmp = '/ho' + 'me/', '/Us' + 'ers/', 'C:' + '\\Us' + 'ers\\', '/tmp/cl' + 'aude-1/'
    bad = [home + 'jane/x.png', f'"{mac}jane/y"', win + 'Jane\\z', win.replace('\\', '\\\\') + 'Jane', 'file://' + home + 'jane/a.md', tmp + 'b']
    good = ['docs/planning/x.md', '../home/index.html', 'web/home/jane.png', home + 'user/x', home + 'web_user', home + 'ark/roms', win + 'name', '/tmp/x', '/home']
    for text in bad:
        assert check_bytes('a.md', text.encode()), 'not found: ' + text
    for text in good:
        assert not check_bytes('a.md', text.encode()), 'found by mistake: ' + text
    module = b'x' * 1000000 + b'"' + base64.b64encode(b'\0' * 6000 + (home + 'jane/src.cpp').encode() + b'\0' * 100) + b'"'
    assert check_bytes('m.js', module), 'not found inside a module'
    print('check_local_paths: self-test passed')


def main():
    if sys.argv[1:] == ['--self-test']:
        self_test()
        return 0
    root = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..')
    names = subprocess.run(['git', '-C', root, 'ls-files', '-z'], capture_output=True, check=True).stdout.decode().split('\0')
    found, looked = [], 0
    for name in names:
        path = os.path.join(root, name)
        if name.startswith('thirdparty/') or not os.path.isfile(path) or os.path.islink(path):
            continue
        looked += 1
        with open(path, 'rb') as fh:
            found += check_bytes(name, fh.read())
    for line in found:
        print('::error::absolute path of a computer in ' + line)
    print(f'check_local_paths: {looked} files, {len(found)} absolute local paths')
    return 1 if found or not looked else 0


if __name__ == '__main__':
    sys.exit(main())
