#!/usr/bin/env node
// shader_notice_test.cjs [REPO]: what web/console/shader.js says about the guard (EPS.Pace.notice, EPS.notices): one plain text for each cause, and none for a good run.
// The page shows them (tools/page_check/guard_check.mjs forces each cause in a browser).
'use strict';
const fs = require('fs'), path = require('path'), vm = require('vm');
const REPO = path.resolve(process.argv[2] || path.join(__dirname, '..', '..'));
let checks = 0, fails = 0;
const check = (c, m) => { checks++; console.log((c ? 'ok   ' : 'FAIL ') + m); if (!c) fails++; };
const ctx = vm.createContext({ window: {}, console, Object, Math, Date, Array, JSON, String, Number, Error, Set, Map, Promise, performance: { now: () => 0 } });
ctx.window.window = ctx.window; ctx.self = ctx.window;
vm.runInContext(fs.readFileSync(path.join(REPO, 'web', 'console', 'shader.js'), 'utf8'), ctx, { filename: 'shader.js' });
const EPS = ctx.window.EPS || ctx.EPS;
check(!!EPS && !!EPS.Pace && !!EPS.notices, 'shader.js gives EPS.Pace and EPS.notices');
const N = EPS.notices;
check(['stopped', 'context', 'slow', 'refused'].every((k) => typeof N[k] === 'string' && N[k].length > 30 && N[k].length < 200 && /^[\x20-\x7e]*$/.test(N[k])), 'one plain text for each cause, short and ASCII');
check(new Set(Object.values(N)).size === 4, 'the four texts are different');
{ const p = EPS.Pace(); p.start(true, false); for (let i = 0; i < 200; i++) p.picture(5, i * 16); check(p.notice() === '', 'a good run says nothing'); }
{ const p = EPS.Pace(); p.start(false, true); check(p.notice() === 'stopped', 'a locked start (the record of a run that stopped the device) says stopped'); }
{ const p = EPS.Pace(); p.start(true, false); p.contextLost(); check(p.notice() === '', 'one lost context says nothing'); p.contextLost(); check(p.notice() === 'context', 'a second lost context says context'); }
{ const p = EPS.Pace(); p.start(false, false); for (let i = 0; i < 20; i++) p.picture(80, i * 80); check(p.notice() === 'slow', 'pictures that stay slow say slow'); }
{ const p = EPS.Pace(); p.start(false, false); p.picture(5000, 0); p.picture(5000, 10); check(p.off() && p.notice() === 'slow', 'a cart given up for taking seconds says slow'); }
{ const p = EPS.Pace(); p.start(false, false); for (let i = 0; i < 8; i++) p.picture(80, i * 80); const l = p.level(); check(l > 0 && p.notice() === 'slow', 'slow with a coarser level'); for (let i = 0; i < 400; i++) p.picture(5, 700 + i * 16); check(p.notice() === '', 'a run that recovers says nothing again'); }
{ // TRY AGAIN: the guard forgets the cart and the run starts new
  const store = {}, st = { getItem: (k) => (k in store ? store[k] : null), setItem: (k, v) => { store[k] = String(v); }, removeItem: (k) => { delete store[k]; } };
  const g = EPS.Guard(st, 't.'); g.lock('k1'); check(g.locked('k1'), 'a lock holds');
  g.tryAgain('k1'); check(!g.locked('k1'), 'TRY AGAIN lifts it');
}
console.log(checks + ' checks, ' + fails + ' failed');
console.log('shader_notice_test: ' + (fails ? 'FAIL' : 'PASS'));
process.exit(fails ? 1 : 0);
