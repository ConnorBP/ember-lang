#!/usr/bin/env python3
"""Every EC_API function of console/core/ember_console.hpp is in EC_EXPORTS of CMakeLists.txt (what the web module exports), and every export names one.

usage: check_ec_exports.py [REPO_ROOT]       check the repository
       check_ec_exports.py --self-test       prove that a missing and a stray export are caught

A function the web module must not export goes on tools/ci/ec_exports_exceptions.txt with its reason (`name reason`).
"""
import os
import re
import sys


def api_names(hpp):
    return set(re.findall(r'^\s*EC_API\b[^;{(]*?\b(ec_\w+)\s*\(', hpp, re.M))


def export_names(cmake):
    out = set()
    for m in re.finditer(r'(?:set|string)\s*\(\s*(?:APPEND\s+)?EC_EXPORTS\s+"([^"]*)"', cmake):
        out |= {n[1:] for n in m.group(1).split(',') if n.startswith('_ec_')}
    return out


def problems(hpp, cmake, exceptions):
    api, exp = api_names(hpp), export_names(cmake)
    out = ['%s is an EC_API function that EC_EXPORTS does not list (add _%s, or put it on the exceptions list with a reason)' % (n, n) for n in sorted(api - exp - exceptions)]
    out += ['_%s is in EC_EXPORTS but no EC_API function of that name is declared' % n for n in sorted(exp - api)]
    out += ['%s is on the exceptions list but is exported or not declared: remove it' % n for n in sorted(exceptions & (exp | (exceptions - api)))]
    return out


def main(argv):
    if argv[1:] == ['--self-test']:
        hpp = 'EC_API int ec_a(void);\nEC_API double ec_b(int x);   // c\n'
        ok = 'set(EC_EXPORTS "_ec_a,_ec_b")\n'
        if problems(hpp, ok, set()):
            print('self-test: a complete list was rejected')
            return 1
        if not problems(hpp, 'set(EC_EXPORTS "_ec_a")\n', set()) or not problems(hpp, ok + 'string(APPEND EC_EXPORTS ",_ec_zz")\n', set()):
            print('self-test: a missing or a stray export was not caught')
            return 1
        print('self-test: complete passes, a missing and a stray export are caught')
        return 0
    root = argv[1] if len(argv) > 1 else os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..')
    hpp = open(os.path.join(root, 'console', 'core', 'ember_console.hpp'), encoding='utf-8').read()
    cmake = open(os.path.join(root, 'CMakeLists.txt'), encoding='utf-8').read()
    exc = set()
    ef = os.path.join(root, 'tools', 'ci', 'ec_exports_exceptions.txt')
    if os.path.exists(ef):
        for line in open(ef, encoding='utf-8'):
            line = line.strip()
            if line and not line.startswith('#'):
                exc.add(line.split()[0])
    probs = problems(hpp, cmake, exc)
    for p in probs:
        print('::error::' + p)
    print('%d EC_API functions, %d exports, %d problems' % (len(api_names(hpp)), len(export_names(cmake)), len(probs)))
    return 1 if probs else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
