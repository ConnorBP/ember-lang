#!/usr/bin/env node
// first_minute_test.cjs <REPO> [module.js] [--only id,id] [--carts DIR] [--sheet]
// Every game as somebody sees it who has never played it.
//   1. for every game of the console and of the Market (not CAIRNLIGHT, which has tests of its own, and not the launcher):
//      - nobody touches a button: within ten seconds a line names the button that begins, and that button does begin
//      - in half a minute of a newcomer's play no word leaves the screen, none lies on another and none stays half covered
//      - a run that is lost says why, names a button, and one or two presses lead back into the game (first_minute/endings.cjs)
//   2. for the games whose first minute was repaired: what was wrong is right (first_minute/repairs.cjs), played with buttons
// Each rule and each repair has a control: the game with the rule broken (or the repair taken out) must fail it.
// --carts DIR runs the same checks on other texts of the games (DIR/id.ember), without the controls. ASCII only. Prints "first_minute_test: PASS".
'use strict';
const fs = require('fs');
const path = require('path');
const argv = process.argv.slice(2);
const opt = (n) => { const i = argv.indexOf(n); return i < 0 ? null : argv[i + 1]; };
const args = argv.filter((a, i) => !a.startsWith('--') && !['--only', '--carts'].includes(argv[i - 1]));
const REPO = path.resolve(args[0] || path.join(__dirname, '..', '..'));
const MODULE = path.resolve(args[1] || path.join(REPO, 'web', 'console', 'ember_console.js'));
const ONLY = opt('--only') ? opt('--only').split(',') : null;
const DIR = opt('--carts');
const G = require('./first_minute/general.cjs');
const ENDINGS = require('./first_minute/endings.cjs');
const REPAIRS = require('./first_minute/repairs.cjs');

const NOT_HERE = ['launcher', 'cairnlight'];
// no run can be lost in these (or a loss is a page of the story): nothing to say why about
const NO_END = {
  hello: 'the first cart of the editor: a spark that moves', homefire: 'a cottage; the fire is lit again with A', romis_castle: 'Romi wakes at the last lantern',
  room_404: 'a story; who is worn out rests', steamworks: 'a chamber is set back with TRY AGAIN', wildfire_karts: 'a race ends with a place', glacier_slide: 'B sets the stage back',
};
const NO_TITLE = ['hello'];      // begins at once

const games = {};
for (const f of fs.readdirSync(path.join(REPO, 'console', 'carts'))) if (f.endsWith('.ember')) games[f.slice(0, -6)] = path.join(REPO, 'console', 'carts', f);
for (const d of fs.readdirSync(path.join(REPO, 'market', 'carts'))) { const f = path.join(REPO, 'market', 'carts', d, 'cart.ember'); if (fs.existsSync(f)) games[d] = f; }
for (const n of NOT_HERE) delete games[n];
const text = (id) => require('./cart_text.cjs').readCartFile(DIR ? path.join(DIR, id + '.ember') : games[id]);      // (with the lines as they are written: the controls change whole lines)

let failures = 0, checks = 0;
const check = (ok, msg) => { checks++; if (!ok) { failures++; console.log('FAIL ' + msg); } return !!ok; };
function change(src, pairs) {
  let s = src;
  for (const [a, b] of pairs) { if (s.split(a).length !== 2) throw new Error('the control is stale, the game has no single: ' + a.slice(0, 100)); s = s.replace(a, () => b); }
  return s;
}

(async () => {
  const M = await require(MODULE)();
  const ids = Object.keys(games).filter((id) => !ONLY || ONLY.includes(id)).sort();
  check(!!ONLY || ids.length >= 30, 'the games are found (' + ids.length + ')');
  for (const id of ids) {
    const src = text(id), said = [];
    if (!NO_TITLE.includes(id)) { const r = G.begins(M, src); check(r.ok, id + ': ' + r.why); if (r.said) said.push(r.said); }
    const f = G.faults(M, src);
    check(f.length === 0, id + ': ' + f.slice(0, 4).join('; '));
    check(!!ENDINGS[id] !== !!NO_END[id], id + ' stands in the table of endings (first_minute/endings.cjs) or in NO_END, not in both');
    if (ENDINGS[id]) { const r = G.ending(M, src, ENDINGS[id]); check(r.ok, id + ', after a loss: ' + r.why); if (r.said) said.push(r.said); }
    for (const [name, rep] of Object.entries(REPAIRS[id] || {})) {
      let r;
      try { r = rep.play(M, src); } catch (e) { r = String(e && e.message || e).slice(0, 200); }
      check(r === true, id + ', ' + name + ': ' + (r === false ? 'not so' : r));
      if (DIR) continue;
      let c;
      try { c = rep.play(M, change(src, rep.control)); } catch (e) { if (/stale/.test(e.message)) throw e; c = 'threw'; }
      check(c !== true, id + ', ' + name + ': the control (the repair taken out) must fail');
    }
    console.log('  ' + id + ': ' + said.join(' / '));
  }

  // ---- the controls of the general rules, on one small game ----
  if (!DIR && !ONLY) {
    const game = (o) => {
      const p = Object.assign({ title: 'PRESS A', tx: 60, score: 'cursor(4, 4); text("SCORE"); num(g_s);', note: '', why: 'THE ROCK HIT YOU', again: 'A: AGAIN', press: 'btnp(4)', over: '' }, o);
      return `global g_m: i64 = 0;\nglobal g_s: i64 = 0;\n@entry fn boot_() -> i64 { return 1; }\n@on_tick\nfn tick() {\n    cls(1); color(7);\n` +
        `    if (g_m == 0) { cursor(50, 40); text("A SMALL GAME"); cursor(${p.tx}, 80); text("${p.title}"); ${p.note} if (${p.press}) { g_m = 1; g_s = 0; } return; }\n` +
        `    ${p.score}\n    if (g_m == 1) { g_s += 1; cursor(40, 60); text("RUN FROM THE ROCK"); if (g_s > 200) { g_m = 2; } return; }\n` +
        `    cursor(60, 50); text("GAME OVER"); cursor(40, 62); text("${p.why}"); cursor(60, 90); text("${p.again}"); ${p.over} if (btnp(4)) { g_m = 1; g_s = 0; }\n}\n`;
    };
    const end = { end: /GAME OVER/, why: /ROCK HIT/ };
    check(G.begins(M, game()).ok && G.faults(M, game()).length === 0 && G.ending(M, game(), end).ok, 'the small game keeps all the rules');
    check(!G.begins(M, game({ title: 'WELCOME' })).ok, 'control: a title that names no button fails');
    check(!G.begins(M, game({ title: 'PRESS START' })).ok, 'control: a title that names a button which does nothing fails');
    check(G.faults(M, game({ tx: 140 })).some((s) => /leaves the screen/.test(s)), 'control: a word that leaves the screen is found');
    check(G.faults(M, game({ note: 'color(12); cursor(52, 42); text("BEST 120");' })).some((s) => /lies on another/.test(s)), 'control: a word on another is found');
    check(G.faults(M, game({ note: 'color(3); rect(46, 38, 20, 9);' })).some((s) => /half covered/.test(s)), 'control: a word half covered is found');
    check(!G.ending(M, game({ why: 'TOO BAD' }), end).ok, 'control: an end without a cause fails');
    check(!G.ending(M, game({ again: 'THANK YOU' }), end).ok, 'control: an end that names no button fails');
    check(!G.ending(M, game({ over: 'if (true) { return; }' }), end).ok, 'control: an end without a way back fails');
  }
  console.log(failures ? 'first_minute_test: FAIL (' + failures + ' of ' + checks + ')' : 'first_minute_test: PASS (' + checks + ' checks, ' + ids.length + ' games)');
  process.exit(failures ? 1 : 0);
})().catch((e) => { console.error(e); process.exit(1); });
