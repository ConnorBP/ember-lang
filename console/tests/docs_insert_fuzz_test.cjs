#!/usr/bin/env node
// docs_insert_fuzz_test.cjs <REPO> [ember_console.js]
// Every caret of every shipped cart and every cart in fixtures/docs_insert goes through planInsert with a call and a declaration (and, in the
// fixtures, a three-line block). docs_insert_judge.cjs says where each plan is wrong, and a lexical check says the inserted text is live code.
// The fixtures that compile also get a marker call compiled at every distinct plan: the compiler must report the marker as unknown, which only
// live code does. hard_parse.ember fails to compile on purpose, so it is judged only. One worker per shipped cart and one for the fixtures.
// DOCS_FUZZ_ONLY=hello,fixtures narrows a development run to the carts whose path holds one of the words; the gate sets nothing. Prints `docs_insert_fuzz_test: PASS`. ASCII only.
'use strict';
const fs = require('fs');
const path = require('path');
const vm = require('vm');
const { Worker, isMainThread, parentPort, workerData } = require('worker_threads');

// What Insert refused on each shipped cart in round 6, at every caret; HOMEFIRE's is also pinned at stride 3 (at % 3 === 0), where round 6 was
// measured. The guard adds no refusal, and every refusal is one of these two messages.
const SHIPPED_REFUSALS = {
  'hello.ember': { call: 0, decl: 887 },
  'last_ember.ember': { call: 0, decl: 23085 },
  'warmlings.ember': { call: 0, decl: 66401 },
  'homefire.ember': { call: 8761, decl: 145273, call3: 2920, decl3: 48420, callRefusal: 'move the caret into a case block or out of the switch' },
};
const DECLARATION_REFUSAL = 'move the caret outside every function to insert a declaration';

function loadPure(web) {
  const ctx = vm.createContext({ window: {}, performance: performance, console: console });
  ['ide_lex.js', 'ide_history.js', 'editor.js', 'ide_md.js', 'ide_docs_data.js', 'ide_docs_ui.js'].forEach((f) => vm.runInContext(fs.readFileSync(path.join(web, f), 'utf8'), ctx, { filename: f }));
  return ctx.window.EP.DocsUI.pure;
}

async function judgeCart(repo, file, withBlock, moduleFile, range) {
  const web = path.join(repo, 'web', 'console'), P = loadPure(web), J = require('./docs_insert_judge.cjs');
  const code = fs.readFileSync(file, 'utf8'), name = path.basename(file), model = J.model(code), maskedBefore = J.mask(code).masked;
  const snippets = [{ id: 'call', text: 'cls(c)', what: 'cls' }, { id: 'declaration', text: 'fn zz_probe() {\n}', what: 'example', decl: true }];
  if (withBlock) snippets.push({ id: 'block', text: 'if (btn(0)) {\n    cls(1);\n}', what: 'example' });
  const stats = {}, refusals = {}, wrong = [], liveCache = new Map();
  snippets.forEach((s) => { stats[s.id] = { carets: 0, refused: 0, placed: 0, misplaced: 0, refused3: 0 }; });
  function live(plan) {
    const key = plan.from + '|' + plan.to + '|' + plan.text;
    if (!liveCache.has(key)) {
      const out = code.slice(0, plan.from) + plan.text + code.slice(plan.to), now = J.mask(out).masked, own = J.mask(plan.text).masked;
      liveCache.set(key, now.slice(plan.from, plan.from + plan.text.length) !== own ? 'NOT LIVE: the inserted text is not live code'
        : now.slice(plan.from + plan.text.length) !== maskedBefore.slice(plan.to) ? 'NOT LIVE: the code after the insert changed lexically' : null);
    }
    return liveCache.get(key);
  }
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
      const why = (s.decl ? J.judgeDeclaration(model, at, plan) : J.judgeStatement(model, at, plan)) || live(plan);
      if (why && !/^AMBIG/.test(why)) { st.misplaced++; if (wrong.length < 12) wrong.push(name + ' ' + s.id + ' caret ' + at + ' line ' + (model.lineAt(at) + 1) + ': ' + why); }
    }
    if (moduleFile) {
      const marked = P.planInsert(code, at, at, 'zz_live_marker()', 'cls');
      if (!marked.error) plans.set(marked.from + '|' + marked.to + '|' + marked.text, marked);
    }
  }
  let dead = [];
  if (moduleFile && name !== 'hard_parse.ember') {
    const M = await require(moduleFile)(), enc = new TextEncoder(), KINDS = new Set(['lex', 'parse', 'sema', 'load', 'lower', 'internal', 'import']);
    const errorsOf = (src) => {
      const bytes = enc.encode(src), at = M._ec_src_buffer(bytes.length);
      M.HEAPU8.set(bytes, at); M._ec_load(bytes.length, 1);
      return M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len()).split('\n').filter(Boolean).map((r) => r.split('\t')).filter((a) => KINDS.has(a[0])).map((a) => a.slice(3).join(' '));
    };
    plans.forEach((marked, key) => {
      const errors = errorsOf(code.slice(0, marked.from) + marked.text + code.slice(marked.to));
      if (!errors.some((e) => /zz_live_marker/.test(e))) dead.push(name + ' plan ' + key.split('|').slice(0, 2).join('-') + ': the marker is not live code');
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
  const HOMEFIRE_WORKERS = 4;
  const split = [];
  shipped.forEach((c) => {
    if (!/homefire/.test(c.file)) { split.push([c]); return; }
    const n = fs.readFileSync(c.file, 'utf8').length;
    for (let k = 0; k < HOMEFIRE_WORKERS; k++) split.push([{ file: c.file, withBlock: false, range: [Math.floor(n * k / HOMEFIRE_WORKERS) + (k ? 1 : 0), Math.floor(n * (k + 1) / HOMEFIRE_WORKERS)] }]);
  });
  const only = process.env.DOCS_FUZZ_ONLY, jobs = split.concat([fixtures]).filter((files) => !only || files.some((f) => only.split(',').some((n) => f.file.indexOf(n) >= 0)));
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
        const callRefusal = pin.callRefusal ? 'call: ' + pin.callRefusal : null;
        if (s.call.refused !== pin.call) fail(c.name + ': ' + s.call.refused + ' refused calls, round 6 refused ' + pin.call);
        if (s.declaration.refused !== pin.decl) fail(c.name + ': ' + s.declaration.refused + ' refused declarations, round 6 refused ' + pin.decl);
        if (pin.call3 !== undefined && s.call.refused3 !== pin.call3) fail(c.name + ': ' + s.call.refused3 + ' refused calls at stride 3, round 6 refused ' + pin.call3);
        if (pin.decl3 !== undefined && s.declaration.refused3 !== pin.decl3) fail(c.name + ': ' + s.declaration.refused3 + ' refused declarations at stride 3, round 6 refused ' + pin.decl3);
        Object.keys(c.refusals).forEach((k) => { if (k !== callRefusal && k !== 'declaration: ' + DECLARATION_REFUSAL) fail(c.name + ': ' + k); });
      }
    });
    console.log('wall ' + ((Date.now() - t0) / 1000).toFixed(0) + ' s, load ' + require('os').loadavg()[0].toFixed(1));
    console.log(failures ? 'docs_insert_fuzz_test: FAIL' : only ? 'docs_insert_fuzz_test: narrowed run, not the gate' : 'docs_insert_fuzz_test: PASS');
    process.exit(failures ? 1 : 0);
  });
}
