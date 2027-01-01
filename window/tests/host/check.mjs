// check.mjs - a very small test helper: ok(condition, name), control(...) for the control of a guard, done() for the last line and the exit code.
// Every guard gets a control: the fault it looks for is put in, and the check must find it (control passes only when the check FAILS on the fault).
export function suite(title) {
  let passed = 0, failed = 0; const t0 = Date.now();
  const say = (good, name, extra) => { if (good) passed++; else failed++; console.log((good ? 'ok   ' : 'FAIL ') + name + (!good && extra ? ' - ' + extra : '')); };
  return {
    ok(cond, name, extra) { say(!!cond, name, extra); },
    eq(got, want, name) { const g = JSON.stringify(got), w = JSON.stringify(want); say(g === w, name, 'got ' + g + ', wanted ' + w); },
    /** problems: the list of faults a check found (empty = it passed). For the control, `faulty` is the check run on a broken copy: it must find something. */
    control(problemsOfFaulty, name) { say(problemsOfFaulty.length > 0, 'control: ' + name + ' (the fault is found)', 'the check did not notice the fault'); },
    done(note = '') { console.log(`${title}: ${passed} passed, ${failed} failed${note ? ' (' + note + ')' : ''}`); return failed === 0; },
    counts: () => ({ passed, failed }),
  };
}
