#!/usr/bin/env python3
"""test_prof_symbolize.py PROF_SYMBOLIZE_PY - short_name() keeps the names that contain "(". Run with python3 -I."""
import importlib.util
import sys

spec = importlib.util.spec_from_file_location('prof_symbolize', sys.argv[1])
mod = importlib.util.module_from_spec(spec)
spec.loader.exec_module(mod)

CASES = [
    ('ember::console::(anonymous namespace)::n_cls(long)', 'ember::console::(anonymous namespace)::n_cls'),
    ('Foo::operator()(int) const', 'Foo::operator()'),
    ('f()', 'f'),
    ('plain_symbol', 'plain_symbol'),
    ('ember::console::(anonymous namespace)::Work::~Work()', 'ember::console::(anonymous namespace)::Work::~Work'),
    ('std::function<void ()>::operator()() const', 'std::function<void ()>::operator()'),
    ('Foo::bar(int (*)(long), char const*) &&', 'Foo::bar'),
]
bad = 0
for given, want in CASES:
    got = mod.short_name(given)
    if got != want:
        print('FAIL: short_name(%r) = %r, wanted %r' % (given, got, want))
        bad += 1
    else:
        print('ok:   %s -> %s' % (given, got))
sys.exit(1 if bad else 0)
