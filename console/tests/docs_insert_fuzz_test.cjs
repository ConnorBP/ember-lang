#!/usr/bin/env node
// docs_insert_fuzz_test.cjs <REPO> [ember_console.js]
// Every caret of every shipped cart and every cart in fixtures/docs_insert goes through planInsert with a call and a declaration (and, in the
// fixtures, a three-line block). docs_insert_judge.cjs says where each plan is wrong: the inserted text must be live code, at a statement
// boundary, in the caret's own function (a lambda body is a function, a named function owns its header lines).
// The fixtures whose baseline compiles without a lex or parse error also get a marker call compiled at every distinct plan: the compiler must
// report the marker as unknown, which only live code does. A fixture named *_chars.ember is judged reading 'x' as a character literal.
// One worker per shipped cart (HOMEFIRE in four) and one per fixture.
// DOCS_FUZZ_SHARD=K/N runs one of N parts (CI). DOCS_FUZZ_ONLY=hello,fixtures narrows a development run to the carts whose path holds one of the words; the gate sets nothing. Prints `docs_insert_fuzz_test: PASS`. ASCII only.
'use strict';
const fs = require('fs');
const path = require('path');
const vm = require('vm');
const { Worker, isMainThread, parentPort, workerData } = require('worker_threads');

// What Insert refuses on each shipped cart, at every caret; HOMEFIRE's is also pinned at stride 3 (at % 3 === 0). A statement is refused for a caret on
// a function header, after a closing brace, or between the braces of data; a declaration for a caret in a function. A shipped cart has no lambda.
const SHIPPED_REFUSALS = {
  'hello.ember': { call: 94, decl: 966 },
  'last_ember.ember': { call: 3498, decl: 53321 },
  'warmlings.ember': { call: 17949, decl: 125814, callRefusal: 'move the caret into a case block or out of the switch' },
  'homefire.ember': { call: 20744, decl: 164200, call3: 6881, decl3: 54741, callRefusal: 'move the caret into a case block or out of the switch' },
  'ridge_run.ember': { call: 9345, decl: 130915 },
  'mosskeep.ember': { call: 11796, decl: 157484, callRefusal: 'put the caret inside a function to insert code' },
  'iron_crater.ember': { call: 3534, decl: 66772 },
  'ember_pong.ember': { call: 2830, decl: 58873 },
  'cinder_run.ember': { call: 6898, decl: 99885, callRefusal: 'put the caret inside a function to insert code' },
  'ember_pinball.ember': { call: 6016, decl: 93335, callRefusal: 'put the caret inside a function to insert code' },
  'blaze_maze.ember': { call: 2813, decl: 71306 },
  'steamworks.ember': { call: 11382, decl: 203075 },
  'tidewatch.ember': { call: 3834, decl: 112002 },
  'sunward.ember': { call: 4390, decl: 118951 },
  'updraft.ember': { call: 3734, decl: 64310 },
  'glasskey_hall.ember': { call: 5310, decl: 113740 },
  'lantern_wall.ember': { call: 7675, decl: 121408 },
  'spire_flight.ember': { call: 6369, decl: 116744 },
  'romis_castle.ember': { call: 15709, decl: 236172 },
  'wyrm_grid.ember': { call: 8108, decl: 74236, callRefusal: ['move the caret into an arm block or out of the match', 'put the caret inside a function to insert code'] },
  'lantern_cross.ember': { call: 6851, decl: 82952, callRefusal: ['move the caret into an arm block or out of the match', 'put the caret inside a function to insert code'] },
  'kiln_stack.ember': { call: 17690, decl: 84236, callRefusal: ['move the caret into an arm block or out of the match', 'put the caret inside a function to insert code'] },
  'drift_rock.ember': { call: 7255, decl: 75053, callRefusal: ['move the caret into an arm block or out of the match', 'put the caret inside a function to insert code'] },
  'prism_break.ember': { call: 7202, decl: 84143, callRefusal: ['move the caret into an arm block or out of the match', 'put the caret inside a function to insert code'] },
  'room_404.ember': { call: 17493, decl: 160217, callRefusal: ['move the caret into an arm block or out of the match', 'put the caret inside a function to insert code'] },
  'wildfire_karts.ember': { call: 8652, decl: 186277, callRefusal: ['put the caret on a line of its own inside the function', 'put the caret inside a function to insert code'] },
  'ember_brawl.ember': { call: 8466, decl: 328980, callRefusal: 'put the caret on a line of its own inside the function' },
  'cairnlight.ember': { call: 75506, decl: 797313, callRefusal: 'put the caret on a line of its own inside the function' },
};
const DECLARATION_REFUSAL = 'move the caret outside every function to insert a declaration';
const NOT_IN_BODY_REFUSAL = 'the caret is not inside a function body: put the caret on an empty line inside a named function\'s body';

function loadPure(web) {
  const ctx = vm.createContext({ window: {}, performance: performance, console: console });
  ['ide_lex.js', 'ide_history.js', 'editor.js', 'ide_md.js', 'ide_docs_data.js', 'ide_docs_ui.js'].forEach((f) => vm.runInContext(fs.readFileSync(path.join(web, f), 'utf8'), ctx, { filename: f }));
  return ctx.window.EP.DocsUI.pure;
}

async function judgeCart(repo, file, withBlock, moduleFile, range) {
  const web = path.join(repo, 'web', 'console'), P = loadPure(web), J = require('./docs_insert_judge.cjs');
  const code = require('./cart_text.cjs').readCartFile(file), name = path.basename(file), model = J.model(code, /_chars\.ember$/.test(name) ? { chars: true } : undefined);
  const snippets = [{ id: 'call', text: 'cls(c)', what: 'cls' }, { id: 'declaration', text: 'fn zz_probe() {\n}', what: 'example', decl: true }];
  if (withBlock) snippets.push({ id: 'block', text: 'if (btn(0)) {\n    cls(1);\n}', what: 'example' });
  const stats = {}, refusals = {}, wrong = [];
  snippets.forEach((s) => { stats[s.id] = { carets: 0, refused: 0, placed: 0, misplaced: 0, refused3: 0 }; });
  const plans = new Map();
  for (let at = range ? range[0] : 0; at <= (range ? range[1] : code.length); at++) {
    for (const s of snippets) {
      const st = stats[s.id]; st.carets++;
      const plan = P.planInsert(code, at, at, s.text, s.what);
      if (plan.error) {
        st.refused++; if (at % 3 === 0) st.refused3++;
        const k = s.id + ': ' + plan.error.replace(/\(line \d+\)/, '(line N)'); refusals[k] = (refusals[k] || 0) + 1;
        continue;
      }
      st.placed++;
      const why = (s.decl ? J.judgeDeclaration : J.judgeStatement)(model, at, plan);
      if (why && !/^AMBIG/.test(why)) { st.misplaced++; if (wrong.length < 12) wrong.push(name + ' ' + s.id + ' caret ' + at + ' line ' + (model.lineAt(at) + 1) + ': ' + why); }
    }
    if (moduleFile) {
      const marked = P.planInsert(code, at, at, 'zz_live_marker()', 'cls');
      if (!marked.error) plans.set(marked.from + '|' + marked.to + '|' + marked.text, marked);
    }
  }
  let dead = [];
  const M = moduleFile ? await require(moduleFile)() : null, enc = new TextEncoder(), KINDS = new Set(['lex', 'parse', 'sema', 'load', 'lower', 'internal', 'import']);
  const errorsOf = (src) => {
    const bytes = enc.encode(src), at = M._ec_src_buffer(bytes.length);
    M.HEAPU8.set(bytes, at); M._ec_load(bytes.length, 1);
    return M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len()).split('\n').filter(Boolean).map((r) => r.split('\t')).filter((a) => KINDS.has(a[0])).map((a) => ({ kind: a[0], message: a.slice(3).join(' ') }));
  };
  if (M && !errorsOf(code).some((e) => e.kind === 'lex' || e.kind === 'parse')) {
    plans.forEach((marked, key) => {
      const errors = errorsOf(code.slice(0, marked.from) + marked.text + code.slice(marked.to));
      if (!errors.some((e) => /zz_live_marker/.test(e.message))) dead.push(name + ' plan ' + key.split('|').slice(0, 2).join('-') + ': the marker is not live code');
    });
    stats.liveness = { distinctPlans: plans.size, notLive: dead.length };
  }
  return { name, length: code.length, stats, refusals, wrong, dead: dead.slice(0, 12) };
}

if (!isMainThread) {
  const { repo, files, moduleFile } = workerData;
  (async () => {
    const out = [];
    for (const f of files) out.push(await judgeCart(repo, f.file, f.withBlock, moduleFile, f.range));
    parentPort.postMessage(out);
  })().catch((e) => { parentPort.postMessage({ crash: String(e && e.stack || e) }); });
} else {
  if (process.argv.length < 3) { console.error('usage: docs_insert_fuzz_test.cjs <REPO> [ember_console.js]'); process.exit(2); }
  const REPO = path.resolve(process.argv[2]), moduleFile = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
  const shipped = fs.readdirSync(path.join(REPO, 'console', 'carts')).filter((f) => f.endsWith('.ember')).sort().map((f) => ({ file: path.join(REPO, 'console', 'carts', f), withBlock: false }));
  const fixtureDir = path.join(REPO, 'console', 'tests', 'fixtures', 'docs_insert');
  const fixtures = fs.readdirSync(fixtureDir).filter((f) => f.endsWith('.ember')).sort().map((f) => ({ file: path.join(fixtureDir, f), withBlock: true }));
  // carts too big for one worker are split into byte ranges, one worker per range: the stats merge by cart name below
  const WORKERS = { 'cairnlight.ember': 8, 'ember_brawl.ember': 4, 'homefire.ember': 4, 'romis_castle.ember': 8, 'steamworks.ember': 4 };
  const split = [];
  shipped.forEach((c) => {
    const parts = WORKERS[path.basename(c.file)];
    if (!parts) { split.push([c]); return; }
    const n = require('./cart_text.cjs').readCartFile(c.file).length;   // (the text as the editor shows it, and as judgeCart reads it: the file is without its indentation)
    for (let k = 0; k < parts; k++) split.push([{ file: c.file, withBlock: false, range: [Math.floor(n * k / parts) + (k ? 1 : 0), Math.floor(n * (k + 1) / parts)] }]);
  });
  // DOCS_FUZZ_SHARD=2/4 runs the second of four parts. The work on a file grows with the square of its length, so the files are dealt
  // out from the largest, each to the part with the least work so far; every file is in exactly one part (CI runs them all).
  const shard = process.env.DOCS_FUZZ_SHARD ? /^(\d+)\/(\d+)$/.exec(process.env.DOCS_FUZZ_SHARD) : null;
  if (process.env.DOCS_FUZZ_SHARD && (!shard || +shard[1] < 1 || +shard[1] > +shard[2])) { console.error('DOCS_FUZZ_SHARD: expected K/N with 1 <= K <= N, not ' + process.env.DOCS_FUZZ_SHARD); process.exit(2); }
  const part = new Map(), load = shard ? new Array(+shard[2]).fill(0) : [];
  if (shard) shipped.concat(fixtures).map((f) => ({ file: f.file, n: fs.statSync(f.file).size })).sort((x, y) => y.n - x.n || (x.file < y.file ? -1 : 1)).forEach((f) => {
    const k = load.indexOf(Math.min.apply(null, load));
    part.set(f.file, k + 1); load[k] += f.n * f.n;
  });
  const only = process.env.DOCS_FUZZ_ONLY, jobs = split.concat(fixtures.map((f) => [f])).filter((files) => !only || files.some((f) => only.split(',').some((n) => f.file.indexOf(n) >= 0)))
    .filter((files) => !shard || part.get(files[0].file) === +shard[1]);
  if (shard) console.log('part ' + shard[0] + ': ' + Array.from(new Set(jobs.map((files) => path.basename(files[0].file)))).join(' '));
  if (process.env.DOCS_FUZZ_LIST) process.exit(jobs.length ? 0 : 1);
  if (!jobs.length) { console.log('FAIL no file to test'); process.exit(1); }
  let failures = 0;
  const fail = (what) => { failures++; console.log('FAIL ' + what); };
  const t0 = Date.now();
  Promise.all(jobs.map((files) => new Promise((resolve) => {
    const w = new Worker(__filename, { workerData: { repo: REPO, files: files, moduleFile: files[0].withBlock ? moduleFile : null } });
    w.on('message', resolve); w.on('error', (e) => resolve({ crash: String(e && e.stack || e) }));
  }))).then((results) => {
    const merged = new Map();
    results.forEach((r) => {
      if (r.crash) { fail('a worker crashed: ' + r.crash); return; }
      r.forEach((c) => {
        const have = merged.get(c.name);
        if (!have) { merged.set(c.name, c); return; }
        Object.keys(c.stats).forEach((k) => Object.keys(c.stats[k]).forEach((f) => { have.stats[k][f] += c.stats[k][f]; }));
        Object.keys(c.refusals).forEach((k) => { have.refusals[k] = (have.refusals[k] || 0) + c.refusals[k]; });
        have.wrong = have.wrong.concat(c.wrong); have.dead = have.dead.concat(c.dead);
      });
    });
    merged.forEach((c) => {
      const s = c.stats, line = c.name;
      const parts = Object.keys(s).map((k) => k + ' ' + JSON.stringify(s[k]).replace(/"/g, ''));
      console.log(line + '  ' + parts.join('  '));
      Object.keys(c.refusals).sort().forEach((k) => console.log('    ' + c.refusals[k] + '  ' + k));
      c.wrong.forEach((w) => fail(w));
      c.dead.forEach((w) => fail(w));
      Object.keys(s).forEach((k) => { if (s[k].misplaced) fail(c.name + ' ' + k + ': ' + s[k].misplaced + ' misplaced'); });
      const pin = SHIPPED_REFUSALS[c.name];
      if (pin) {
        const callRefusals = [].concat(pin.callRefusal || []).map((r) => 'call: ' + r);   // one reason, or a list of them
        if (s.call.refused !== pin.call) fail(c.name + ': ' + s.call.refused + ' refused calls, the pin is ' + pin.call);
        if (s.declaration.refused !== pin.decl) fail(c.name + ': ' + s.declaration.refused + ' refused declarations, the pin is ' + pin.decl);
        if (pin.call3 !== undefined && s.call.refused3 !== pin.call3) fail(c.name + ': ' + s.call.refused3 + ' refused calls at stride 3, the pin is ' + pin.call3);
        if (pin.decl3 !== undefined && s.declaration.refused3 !== pin.decl3) fail(c.name + ': ' + s.declaration.refused3 + ' refused declarations at stride 3, the pin is ' + pin.decl3);
        Object.keys(c.refusals).forEach((k) => { if (callRefusals.indexOf(k) < 0 && k !== 'call: ' + NOT_IN_BODY_REFUSAL && k !== 'declaration: ' + DECLARATION_REFUSAL) fail(c.name + ': ' + k); });
      }
    });
    console.log('wall ' + ((Date.now() - t0) / 1000).toFixed(0) + ' s, load ' + require('os').loadavg()[0].toFixed(1));
    console.log(failures ? 'docs_insert_fuzz_test: FAIL' : only ? 'docs_insert_fuzz_test: narrowed run, not the gate' : shard ? 'docs_insert_fuzz_test: part ' + shard[0] + ' PASS' : 'docs_insert_fuzz_test: PASS');
    process.exit(failures ? 1 : 0);
  });
}
