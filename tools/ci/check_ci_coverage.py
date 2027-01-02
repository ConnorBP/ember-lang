#!/usr/bin/env python3
"""Fail when a test exists that no pull-request CI job runs.

Checked against .github/workflows/ci.yml (filter-plugin.yml is path- and
branch-filtered and not counted; see the exceptions file):
  1. every ctest name: registered literally in a CMakeLists.txt/.cmake, or listed
     by `ctest -N` in the configured build directories (--build-dir for the
     default configuration, --console-build-dir for one configured with
     -DEMBER_BUILD_LINUX_CONSOLE=ON). The `ctest` command lines of ci.yml are
     replayed with their -R/-E/-L/-LE filters. A name that exists only with the
     console option must be matched by a job that builds with that option.
     Jobs and steps marked continue-on-error do not count.
  2. every test script (console/tests/*_test.cjs, test_*.sh, ...): its file name
     must be reachable from ci.yml through file names written in scripts that run
     (a `for id in a b c` loop or a matrix `tests:` list expands ${id}) or in the
     add_test() of a ctest that runs.
Anything in neither must be in tools/ci/ci_coverage_exceptions.txt with a reason
(`name reason`, or `re:PATTERN reason` for a regular expression over names;
`#` starts a comment). An exception that is not needed any more fails too.

usage: check_ci_coverage.py --build-dir DIR [--console-build-dir DIR]
         [--inject-ctest NAME[@console]] [--inject-script PATH] [--inject-exception 'NAME reason'] [--workflow FILE]
The --inject options and --workflow only exist for tools/ci/test_check_ci_coverage.sh, which
proves that the check goes red.
"""
import os, re, subprocess, sys

ROOT = subprocess.check_output(['git', 'rev-parse', '--show-toplevel'], text=True,
                               cwd=os.path.dirname(os.path.abspath(__file__))).strip()
WORKFLOW = '.github/workflows/ci.yml'
if '--workflow' in sys.argv:   # for the self-test: a changed copy of ci.yml
    WORKFLOW = sys.argv[sys.argv.index('--workflow') + 1]
WORKFLOWS = [WORKFLOW]
EXC_FILE = 'tools/ci/ci_coverage_exceptions.txt'


# Names that exist in neither configured tree (Windows, macOS, emscripten, VST3 and arm64-only registrations) are claimed by the jobs
# that configure for them; an unfiltered ctest line of another job does not count for them.
CLAIMS = [
    (r'^(win64_abi|bundler_test|binding_abi|ember_cli_pipe_live|keyed_dispatch_(codegen|extensions|hot_reload|modules|outer_thunk)|polymorphic_(cli|pass)|v0_4_hardening|bench_ember_vs_as)$', ['build-test']),
    (r'^(aapcs64_classify|emit_arm64|x18_avoidance|keyed_dispatch_arm64_reject|coroutine_darwin|jit_memory_darwin)$', ['macos-arm64', 'linux-arm64-qemu']),
    (r'^(coroutine_linux_arm64|jit_memory_linux_arm64|emit_arm64_num)$', ['linux-arm64-qemu']),
    (r'^(console_abi|console_interp_bytecode|console_cart_wasm|console_cart_image_web|console_region_store|console_market_words|console_warmlings|wasm_interp_acceptance|wasm_lists)$', ['wasm']),
    (r'^vst3_', ['vst3-windows']),
    (r'^window_', ['window']),      # window/CMakeLists.txt is a project of its own
    (r'^(fp|hb)_', []),
]


def claim_jobs(n):
    for rx, jobs in CLAIMS:
        if re.search(rx, n):
            return jobs
    return None


def strip_comments(text, js=False):
    """text without comments: a script name in a comment is no proof that the script runs.
    Shell/python/cmake/yaml run blocks: from a '#' at the start of a line or after blanks to the end of the line.
    JavaScript (js=True): /* ... */ blocks and // to the end of the line (not after a ':' as in a URL)."""
    if js:
        text = re.sub(r'/\*.*?\*/', ' ', text, flags=re.S)
        return re.sub(r'(^|[^:])//[^\n]*', r'\1', text)
    return re.sub(r'(^|\s)#[^\n]*', r'\1', text)


def read(p):
    with open(os.path.join(ROOT, p), encoding='utf-8', errors='replace') as f:
        return f.read()


def tracked():
    return subprocess.check_output(['git', 'ls-files'], cwd=ROOT, text=True).split('\n')


def balanced(text, start):
    """text of the parenthesis group opening at text[start] == '('."""
    d = 0
    for i in range(start, len(text)):
        if text[i] == '(':
            d += 1
        elif text[i] == ')':
            d -= 1
            if d == 0:
                return text[start + 1:i]
    return text[start + 1:]


def cmake_tests(files):
    """[(name pattern, statement text, labels)] for each add_test(NAME ...)."""
    out = []
    labels = {}
    for p in files:
        t = read(p)
        for m in re.finditer(r'set_tests_properties\s*\(', t):
            body = balanced(t, m.end() - 1)
            lm = re.search(r'LABELS\s+("?)([\w;]+)\1', body)
            if lm:
                for n in body.split('PROPERTIES')[0].split():
                    labels.setdefault(n, set()).update(lm.group(2).split(';'))
    for p in files:
        t = read(p)
        for m in re.finditer(r'add_test\s*\(\s*NAME\s+(\S+)', t):
            body = balanced(t, m.end() - len(m.group(0)) + m.group(0).index('('))
            out.append((m.group(1), body + '\n#FILE ' + p))
    return out, labels


def workflow_text():
    """the text of the jobs and steps that count (no continue-on-error)."""
    import yaml
    doc = yaml.safe_load(read(WORKFLOW))
    parts = []
    for job, jd in (doc.get('jobs') or {}).items():
        if jd.get('continue-on-error') is True:
            continue
        parts.append(yaml.safe_dump(jd.get('strategy', {}), width=10 ** 9))
        for st in jd.get('steps', []):
            if st.get('continue-on-error') is not True:
                parts.append(strip_comments(st.get('run', '') or ''))
    return '\n'.join(parts)


def matrix_entries(jd):
    """the combinations of strategy.matrix (lists multiplied, plus every include entry)."""
    mx = (jd.get('strategy') or {}).get('matrix') or {}
    if not isinstance(mx, dict):
        return [{}]
    keys = [k for k in mx if k not in ('include', 'exclude') and isinstance(mx[k], list)]
    combos = [{}]
    for k in keys:
        combos = [dict(c, **{k: v}) for c in combos for v in mx[k]]
    if mx.get('include') and not keys:
        combos = [dict(i) for i in mx['include']]
    elif mx.get('include'):
        combos += [dict(i) for i in mx['include']]
    return combos or [{}]


def workflow_ctests():
    """[(job, needs_console, filters, matrix_entry)] for every counted ctest command of ci.yml."""
    import yaml
    doc = yaml.safe_load(read(WORKFLOW))
    cmds = []
    for job, jd in (doc.get('jobs') or {}).items():
        if jd.get('continue-on-error') is True:
            continue
        for entry in matrix_entries(jd):
            # whether THIS machine of the job builds the console: one group of a matrix can do so while the others do not (linux-arm64-qemu)
            jtext = yaml.safe_dump({k: v for k, v in jd.items() if k != 'strategy'}, width=10**9)
            for k, v in entry.items():
                jtext = jtext.replace('${{ matrix.%s }}' % k, str(v))
            console = bool(re.search(r'EMBER_BUILD_(LINUX_CONSOLE|POCKET_NATIVE)=ON', jtext))
            for st in jd.get('steps', []):
                if st.get('continue-on-error') is True or 'run' not in st:
                    continue
                run = st['run']
                for k, v in entry.items():
                    run = run.replace('${{ matrix.%s }}' % k, str(v))
                t = re.sub(r'\\\n\s*', ' ', run)
                for line in t.split('\n'):
                    if line.lstrip().startswith('#'):
                        continue
                    m = re.search(r'(^|[;&|]\s*)\s*ctest\s(.*)$', line)
                    if not m:
                        continue
                    toks = []
                    for tk in re.findall(r"'[^']*'|\"[^\"]*\"|\S+", m.group(2)):
                        if tk in ('|', '||', '&&', ';') or tk.startswith(('>', '2>', '#')):
                            break
                        toks.append(tk)
                    fl = {}
                    i = 0
                    while i < len(toks):
                        if toks[i] in ('-R', '-E', '-L', '-LE', '-I') and i + 1 < len(toks):
                            fl[toks[i]] = toks[i + 1].strip('\'"')
                            i += 2
                        else:
                            i += 1
                    if '${' in line or '$(' in line.replace('$(nproc)', '').replace('$(sysctl -n hw.ncpu)', ''):
                        print('::error::ctest line with an unexpanded variable (the coverage check cannot read it): ' + line.strip())
                        sys.exit(1)
                    cmds.append((job, console, fl, entry))
    return cmds


def check_strides(cmds):
    """ctest -I K,,N in a matrix: every K from 1 to N must be there."""
    seen = {}
    for job, _, fl, _e in cmds:
        m = re.match(r'^(\d+),,(\d+)$', fl.get('-I', ''))
        if m:
            key = (job, m.group(2), tuple(sorted((k, v) for k, v in fl.items() if k != '-I')))
            seen.setdefault(key, set()).add(int(m.group(1)))
    bad = []
    for (job, n, _), ks in seen.items():
        if ks != set(range(1, int(n) + 1)):
            bad.append('job %s runs ctest -I K,,%s for K in %s only' % (job, n, sorted(ks)))
    return bad


def selected(name, labs, fl):
    if '-R' in fl and not re.search(fl['-R'], name):
        return False
    if '-E' in fl and re.search(fl['-E'], name):
        return False
    if '-L' in fl and not any(re.search(fl['-L'], l) for l in labs):
        return False
    if '-LE' in fl and any(re.search(fl['-LE'], l) for l in labs):
        return False
    return True


def exceptions():
    ex = {}
    for x in args('--inject-exception'):
        k, _, v = x.partition(' ')
        ex[k] = v or 'injected'
    for ln in read(EXC_FILE).split('\n'):
        ln = ln.strip()
        if not ln or ln.startswith('#'):
            continue
        parts = ln.split(None, 1)
        if len(parts) < 2:
            print('::error::%s: exception without a reason: %s' % (EXC_FILE, ln))
            sys.exit(1)
        ex[parts[0]] = parts[1]
    return ex


def ctest_names(bd):
    """{name: set(labels)} of a configured build directory."""
    res = {}
    out = subprocess.check_output(['ctest', '-N', '--test-dir', bd], text=True)
    for ln in out.split('\n'):
        m = re.match(r'\s*Test\s+#\d+:\s+(\S+)', ln)
        if m:
            res[m.group(1)] = set()
    return res


def arg(flag):
    return sys.argv[sys.argv.index(flag) + 1] if flag in sys.argv else None


def args(flag):
    return [sys.argv[i + 1] for i, a in enumerate(sys.argv) if a == flag]


def main():
    bd, cbd = arg('--build-dir'), arg('--console-build-dir')
    if not bd:
        print('usage: check_ci_coverage.py --build-dir DIR [--console-build-dir DIR]')
        return 2
    files = tracked() + args('--inject-script')
    cm = [f for f in files if f.endswith('CMakeLists.txt') and not f.startswith('thirdparty/')] + \
         [f for f in files if f.endswith('.cmake') and not f.startswith('thirdparty/')]
    stmts, labels = cmake_tests(cm)
    stat_by_name = {}
    patterns = []
    for n, body in stmts:
        if '$' in n:
            patterns.append((re.compile('^' + re.sub(r'\$\{[^}]*\}', '.+', re.escape(n).replace(r'\$', '$').replace(r'\{', '{').replace(r'\}', '}')) + '$'), body))
        else:
            stat_by_name.setdefault(n, body)
    default = ctest_names(bd)
    console = ctest_names(cbd) if cbd else {}
    names = {}       # name -> labels
    only_console = set()
    for n in set(stat_by_name) | set(default) | set(console):
        names[n] = set(labels.get(n, set()))
    for n in console:
        if n not in default:
            only_console.add(n)
    for inj in args('--inject-ctest'):
        n, _, where = inj.partition('@')
        names[n] = set()
        if where == 'console':
            only_console.add(n)
    # labels of the configured names (set_tests_properties with a list or a loop is invisible to the text scan)
    for lab in sorted({l for s in labels.values() for l in s} | {'soak', 'backend_conf'}):
        for d in [x for x in (bd, cbd) if x]:
            out = subprocess.check_output(['ctest', '-N', '--test-dir', d, '-L', '^%s$' % lab], text=True)
            for ln in out.split('\n'):
                m = re.match(r'\s*Test\s+#\d+:\s+(\S+)', ln)
                if m and m.group(1) in names:
                    names[m.group(1)].add(lab)
    for n in list(names):
        if n not in stat_by_name:
            for pat, body in patterns:
                if pat.match(n):
                    stat_by_name[n] = body
                    break
    import yaml
    job_vst3 = {j: 'EMBER_BUILD_VST3=ON' in yaml.safe_dump(jd) for j, jd in (yaml.safe_load(read(WORKFLOW)).get('jobs') or {}).items()}
    cmds = workflow_ctests()
    vst3_only = {n for n, body in stat_by_name.items() if re.search(r'#FILE examples/(filter_plugin|music_plugin)/', body)}
    planted = {x.partition('@')[0] for x in args('--inject-ctest')}      # (with the @console of the self-test cut off, or the planted name would be red for another reason)
    static_only = {n for n in names if n not in default and n not in console and n not in planted}
    covered = set()
    for n, labs in names.items():
        for job, needs_console, fl, _e in cmds:
            if n in only_console and not needs_console:
                continue
            if n in vst3_only and not job_vst3.get(job):
                continue
            if n in static_only:
                cj = claim_jobs(n)
                if cj is None or job not in cj:
                    continue
            if selected(n, labs, fl):
                covered.add(n)
                break
    ex = exceptions()
    stride_bad = check_strides(cmds)
    exact = {k: v for k, v in ex.items() if not k.startswith(('re:', 'qemu:'))}
    rx = {k: re.compile(k[3:]) for k in ex if k.startswith('re:')}

    def excepted(n):
        return n in exact or any(r.search(n) for r in rx.values())
    bad = [('ctest stride', m) for m in stride_bad]
    for n in sorted(static_only):
        if claim_jobs(n) is None and not excepted(n):
            bad.append(('ctest registered only in a configuration this check does not build, and no job is named for it in CLAIMS', n))
    used = set()
    for n in sorted(names):
        if n in covered:
            continue
        if excepted(n):
            used.add(n if n in exact else next(k for k, r in rx.items() if r.search(n)))
        else:
            bad.append(('ctest', n))
    for n in sorted(exact):
        if n in names and n in covered:
            bad.append(('stale exception (the test is covered now)', n))
    for k in sorted(rx):
        if any(rx[k].search(n) and n in covered for n in names) and not any(rx[k].search(n) and n not in covered for n in names):
            bad.append(('stale exception (every match is covered now)', k))

    # ---- the groups of linux-arm64-qemu: every test in exactly one group, or in the K/N sixths of a sharded one
    arm = [(e, fl) for j, _c, fl, e in cmds if j == 'linux-arm64-qemu']
    if not arm:
        bad.append(('job', 'linux-arm64-qemu has no ctest command'))
    qex = [re.compile(k[8:]) for k in ex if k.startswith('qemu:re:')]
    qex_exact = {k[5:] for k in ex if k.startswith('qemu:') and not k.startswith('qemu:re:')}
    for n in sorted(default):
        labs = names.get(n, set())
        hits = [e for e, fl in arm if selected(n, labs, fl)]
        left_out = n in qex_exact or any(r.search(n) for r in qex)
        if not hits and not left_out:
            bad.append(('ctest of linux-arm64-qemu (selected by no group)', n))
        elif hits and left_out:
            bad.append(('qemu exception that a group selects', n))
        elif len(hits) > 1 and n != 'fuzz_em_seeds':
            shards = [e.get('shard') for e in hits]
            ok = all(shards)
            if ok:
                nn = {x.split('/')[1] for x in shards}
                ok = len(nn) == 1 and sorted(int(x.split('/')[0]) for x in shards) == list(range(1, int(nn.pop()) + 1))
            if not ok:
                bad.append(('ctest of linux-arm64-qemu selected by %d groups that are not the complete shards of one test (%s)'
                            % (len(hits), ', '.join('%s %s' % (e.get('group'), e.get('shard') or 'whole') for e in hits)), n))
        elif len(hits) == 1 and hits[0].get('shard') and n in ('math_semantics_matrix', 'ember_test_cli'):
            bad.append(('ctest of linux-arm64-qemu with only one of its shards', n))

    # ---- scripts
    cand_re = re.compile(r'(^|/)(test_[^/]*|[^/]*_test\.(cjs|mjs|js|sh|py)|run_[a-z_]*tests?\.sh|[^/]*_tests\.(sh|py)|check_[^/]*\.(sh|py|cjs))$')
    scripts = [f for f in files if re.search(r'\.(sh|cjs|mjs|js|py)$', f) and cand_re.search(f)
               and not f.startswith(('thirdparty/', 'web/', 'tests/lang/', 'tests/fuzz/corpus/'))]
    basename_of = {}
    for f in files:
        basename_of.setdefault(os.path.basename(f), []).append(f)
    reach = set()
    work = []

    matrix_vals = set()
    wtext = workflow_text()
    for m in re.finditer(r'tests:\s*[\'"]?([^\n\'"]*)', wtext):
        matrix_vals.update(x.split(':')[0] for x in m.group(1).split())

    def mention(text, js=False):
        text = strip_comments(text, js)
        for w in set(re.findall(r'[A-Za-z0-9_.\-]+\.(?:sh|cjs|mjs|js|py)\b', text)):
            for f in basename_of.get(w, []):
                if f not in reach:
                    reach.add(f)
                    work.append(f)
        # templates such as ${id}_test.cjs: expanded with the values of a
        # `for id in a b c;` loop in the same text, or of a matrix `tests:` list
        # (every loop over the same variable counts: check_console_web.sh has several `for t in ...` loops, and the last one used to hide the others)
        loops = {}
        for m in re.finditer(r'for\s+(\w+)\s+in\s+([^;]+);\s*do', text):
            loops.setdefault(m.group(1), []).extend(m.group(2).split())
        for tm in set(t for t in re.split(r'[\s"\'=:(),;]+', text) if '$' in t and re.search(r'\.(sh|cjs|mjs|js|py)$', t)):
            vm = re.search(r'\$\{?(\w+)\}?[^$]*$', tm)
            vals = loops.get(vm.group(1)) or (sorted(matrix_vals) if vm.group(1) == 'n' else [])
            for v in vals:
                b = os.path.basename(re.sub(r'\$\{?%s\}?' % vm.group(1), v, tm))
                for f in basename_of.get(b, []):
                    if f not in reach:
                        reach.add(f)
                        work.append(f)
    mention(wtext)
    # the add_test bodies of every covered ctest
    for n in covered:
        if n in stat_by_name:
            mention(stat_by_name[n])
    while work:
        f = work.pop()
        if f.startswith('tools/ci/') or not os.path.exists(os.path.join(ROOT, f)):
            continue    # the check and its self-test name fake scripts on purpose
        if f.endswith(('.sh', '.cjs', '.mjs', '.py')) or (f.endswith('.js') and not f.startswith('web/')):
            mention(read(f), f.endswith(('.cjs', '.mjs', '.js')))
    for f in sorted(scripts):
        if f not in reach and f not in exact:
            bad.append(('script', f))
        if f in reach and f in exact:
            bad.append(('stale exception (the script runs now)', f))
    for k, n in bad:
        print('::error::%s not run by any pull-request CI job: %s (run it in a job, or give it a reason in %s)' % (k, n, EXC_FILE))
    print('ci coverage: %d ctest names (%d covered, %d only with the console option), %d scripts, %d exceptions, %d problems'
          % (len(names), len(covered), len(only_console), len(scripts), len(ex), len(bad)))
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
