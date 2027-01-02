#!/usr/bin/env node
// cairnlight_make_page_test.cjs <REPO> <module.js>   (CART_FILE=path runs another bundled cart)
// The make page (menu.ember): the recipes are in five groups (TOOLS, HOUSE, FOOD, LIGHT, BUILD), each recipe in exactly one; L1 and R1 change the group by the real buttons
// (past the ends they return to the satchel, and the satchel's L1 and R1 open the first and the last group); the down button reaches every recipe of a group;
// what can be made now comes first; the recipe the goal needs next is known (goal_recipe); the last group is remembered (settings slot 11) and comes back after a reload.
// ASCII only. Prints "cairnlight_make_page_test: PASS".
'use strict';
const fs = require('fs');
const path = require('path');
const L = require('./cairnlight_lib.cjs');
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
let failures = 0;
const check = (c, msg) => { if (!c) { failures++; console.log('FAIL ' + msg); } else console.log('ok   ' + msg); return !!c; };
const BTN = { A: 4, B: 5, UP: 2, DOWN: 3, L1: 10, R1: 11 };
const bit = (b) => 1 << b;
(async () => {
  const M = await L.openModule(MODULE);
  const s = new L.Sess(M);
  s.start(L.instrument(process.env.CART_FILE ? require('./cart_text.cjs').readCartFile(process.env.CART_FILE) : L.cartSource(REPO), 1));
  let st = s.tick(0);
  while (st.mode === 0) st = s.tick(0);
  s.cmd(2); s.tick(0);
  const press = (b) => { s.tick(bit(b)); s.tick(0); };
  // [group, count, page, cursor, goal recipe, ...the recipes of the list]
  const peek = () => { s.cmd(81); const e = s.tick(0).extra; return { grp: e[0], n: e[1], page: e[2], cur: e[3], goal: e[4], list: e.slice(5, 5 + e[1]) }; };
  const NREC = (() => { s.cmd(36, 0); return s.tick(0).extra[1]; })();
  s.cmd(43, 0); s.tick(0); for (let i = 0; i < 8; i++) s.tick(0);   // the satchel, held open past its first ticks
  let p = peek();
  check(p.page === 0, 'make page: the satchel is open');
  // the satchel's R1 opens the first group; R1 steps through the five and back to the satchel
  const seq = [];
  for (let i = 0; i < 6; i++) { press(BTN.R1); p = peek(); seq.push(p.page === 1 ? p.grp : 's'); }
  check(seq.join(',') === '0,1,2,3,4,s', 'make page: R1 goes through the groups and back to the satchel (' + seq.join(',') + ')');
  const seq2 = [];
  for (let i = 0; i < 6; i++) { press(BTN.L1); p = peek(); seq2.push(p.page === 1 ? p.grp : 's'); }
  check(seq2.join(',') === '4,3,2,1,0,s', 'make page: L1 goes the other way (' + seq2.join(',') + ')');
  // every recipe is in exactly one group, and the down button reaches each of them
  const seen = new Map(); let all = 0;
  for (let g = 0; g < 5; g++) {
    s.cmd(82, g); s.tick(0);
    p = peek();
    all += p.n;
    p.list.forEach((r) => seen.set(r, (seen.get(r) || 0) + 1));
    const walked = [];
    for (let k = 0; k < p.n + 2; k++) { walked.push(peek().cur); press(BTN.DOWN); }
    check(walked.slice(0, p.n).every((c, i) => c === i), 'make page: group ' + g + ': down visits every row in turn (' + walked.slice(0, p.n).join(',') + ')');
    const q = peek();
    check(q.cur === p.n - 1 && p.n >= 2, 'make page: group ' + g + ' has ' + p.n + ' recipes and the down button reaches the last (cursor ' + q.cur + ')');
  }
  // (the keg, the track, the cart, the bucket, the belt, the spout, the five parts of cords and the bell are recipes of the Long Land only: this island's page holds all the others)
  const here = NREC - 12;
  check(all === here && seen.size === here && [...seen.values()].every((v) => v === 1), 'make page: the five groups hold all ' + here + ' recipes of this world, each once (' + seen.size + ' different, ' + all + ' rows)');
  // what can be made now comes first: with one cinderwood the boards are makeable, the crate (boards and resin) is not
  s.cmd(37, 0, 6, 4); s.tick(0);   // slot 0: four cinderwood (B_WOOD 6)
  s.cmd(82, 1); s.tick(0);
  p = peek();
  const makeable = p.list.map((r) => { s.cmd(36, r); return s.tick(0).extra[0] === 0; });
  let firstBad = makeable.indexOf(false); const lastGood = makeable.lastIndexOf(true);
  check(makeable[0] === true && (firstBad < 0 || firstBad > lastGood), 'make page: what can be made comes first (' + makeable.map((m) => (m ? 'y' : 'n')).join('') + ')');
  // the goal's next recipe is known
  const goalAt = (done) => { s.cmd(42, done); s.tick(0); return peek().goal; };
  const g3 = goalAt(7), g4 = goalAt(15);
  check(g3 === 3 && g4 === 4, 'make page: the goal needs the workstone (' + g3 + ') and then the pick (' + g4 + ')');
  // from the satchel, R1 and L1 open the page at the group used last (not the first or the last)
  s.cmd(82, 2); s.tick(0); for (let i = 0; i < 6; i++) s.tick(0);
  press(BTN.B); s.cmd(43, 0); s.tick(0); for (let i = 0; i < 8; i++) s.tick(0);
  press(BTN.R1); p = peek();
  check(p.page === 1 && p.grp === 2, 'make page: R1 from the satchel opens the group used last (' + p.grp + ')');
  s.cmd(82, 3); s.tick(0); for (let i = 0; i < 6; i++) s.tick(0);
  press(BTN.B); s.cmd(43, 0); s.tick(0); for (let i = 0; i < 8; i++) s.tick(0);
  press(BTN.L1); p = peek();
  check(p.page === 1 && p.grp === 3, 'make page: L1 from the satchel opens the group used last, too (' + p.grp + ')');
  // BUILD (group 4) holds structural building pieces: bricks, ladder, stairs, half block, slate brick, signpost, slate, slab
  s.cmd(82, 4); s.tick(0);
  const buildList = peek().list;
  check([15, 27, 28, 29, 30, 31, 33, 35].every((r) => buildList.includes(r)) && buildList.length === 8, 'make page: BUILD holds bricks, ladder, stairs, half block, slate brick, sign, slate, slab (' + buildList.join(',') + ')');
  // the last group is remembered: close, open again, and after a reload of the settings
  s.cmd(82, 3); s.tick(0); press(BTN.R1); press(BTN.L1);   // a real change: 4 then 3
  p = peek();
  const was = p.grp;
  for (let i = 0; i < 6; i++) s.tick(0);
  press(BTN.B);
  s.cmd(43, 1); s.tick(0);
  check(peek().grp === was && peek().page === 1, 'make page: the group is the last one used when the page opens again (' + was + ')');
  s.cmd(82, 0); s.tick(0);
  s.cmd(78); s.tick(0);
  check(peek().grp === was, 'make page: the group is kept in the settings and comes back after a reload (' + peek().grp + ')');
  if (failures) { console.log('cairnlight_make_page_test: ' + failures + ' FAILED'); process.exit(1); }
  console.log('cairnlight_make_page_test: PASS');
})().catch((e) => { console.error(e); process.exit(1); });
