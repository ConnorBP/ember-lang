#!/usr/bin/env python3
"""test_prof_symbolize.py PROF_SYMBOLIZE_PY - short_name() keeps the names that contain "(", and the tool uses it end to end
(a sample file, a map and a fake nm). Run with python3 -I -B (no __pycache__ in the source tree)."""
import importlib.util
import os
import subprocess
import sys
import tempfile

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

# End to end: main() must name the symbol with short_name (a split on '(' would report "ember::" for both).
tmp = tempfile.mkdtemp(prefix='prof_symbolize_test.')
made = []
def put(name, text, mode=0o644):
    path = os.path.join(tmp, name)
    with open(path, 'w') as f:
        f.write(text)
    os.chmod(path, mode)
    made.append(path)
    return path
try:
    nm = put('fake_nm', "#!/bin/sh\nprintf '0000000000001000 T ember::(anonymous namespace)::foo(int)\\n"
                        "0000000000002000 T Foo::operator()(int) const\\n'\n", 0o755)
    prof = put('sample.prof', 'MAPS\n00400000-00500000 r-xp 00000000 08:01 1 /x/some_bin\nJIT\nPCS\n401010\n401020\n402008\n')
    out = subprocess.run([sys.executable, '-I', '-B', sys.argv[1], prof, '/x/some_bin', nm], capture_output=True, text=True).stdout
    for want in ('ember::(anonymous namespace)::foo', 'Foo::operator()'):
        lines = [l for l in out.split('\n') if l.strip().endswith(want)]
        if not lines:
            print('FAIL: the end-to-end profile does not name %r:\n%s' % (want, out))
            bad += 1
        else:
            print('ok:   end to end names %s' % want)
finally:
    for path in made:
        os.remove(path)
    os.rmdir(tmp)
sys.exit(1 if bad else 0)
