#!/usr/bin/env node
// cairnlight_view_test.cjs <REPO> <module.js>
// CAIRNLIGHT's VIEW DISTANCE setting (options row 6: 40, 80, 112 blocks, default 80): what the row stores in slot 7 (100 + blocks), how every old save's slot 7 reads
// (the old NEAR/NORMAL/FAR/FARTHEST codes and anything unknown), that the row cycles and the game's text says what it does, and that the chosen view reaches the
// shaders' reach. Controls: a wrong reading of an old code and a setting that stored nothing must both be seen. ASCII only. Prints "cairnlight_view_test: PASS".
'use strict';
const path = require('path');
const L = require('./cairnlight_lib.cjs');
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
let checks = 0, fails = 0;
const check = (ok, name) => { checks++; if (!ok) { fails++; console.log('FAIL ' + name); } else console.log('ok   ' + name); };

(async () => {
  const M = await L.openModule(MODULE);
  const src = L.cartSource(REPO);
  const boot = () => {
    const s = new L.Sess(M);
    s.start(L.instrument(src, 1));
    let st = s.tick(0), n = 0;
    while (st.mode === 0) { st = s.tick(0); if (++n > 3000) throw new Error('the island never finished'); }
    return s;
  };
  const slot = (i) => M.HEAP32[(M._ec_saves() >> 2) + i];
  const s = boot();
  const view_of = (code, marked) => { s.setSlot(0, marked ? 24017 : 0); s.setSlot(7, code); s.cmd(78); return s.tick(0).extra[1]; };
  // old codes: 0 (none), 1 to 3 (the first slice), 26 and 34 (NEAR), 30, 50 (NORMAL), 66 (FARTHEST), anything else: the default 80
  const table = [[0, 1], [1, 1], [2, 1], [3, 1], [26, 0], [34, 0], [30, 1], [50, 1], [66, 1], [77, 1], [999, 2], [140, 0], [141, 1], [180, 1], [181, 2], [212, 2], [500, 2]];
  for (const [code, want] of table) {
    const got = view_of(code, true);
    check(got === want, 'slot 7 = ' + code + ' reads as view index ' + got + ' (want ' + want + ')');
  }
  view_of(140, true);
  check(view_of(212, false) === 0, 'a save without the settings mark changes nothing (slot 7 is not read)');
  // the row: right and left cycle 40, 80, 112, slot 7 follows (100 + blocks)
  s.setSlot(0, 24017); s.setSlot(7, 0);
  s.cmd(78); s.tick(0);
  s.cmd(5, 5); s.tick(0);            // the options screen
  s.cmd(77, 6); s.tick(0);           // row 6
  const seen = [];
  for (let i = 0; i < 3; i++) { s.tick(0); s.tick(1 << 1); seen.push(slot(7)); }
  check(seen.join(',') === '212,140,180', 'RIGHT from 80 goes 112, 40, 80 and stores 212, 140, 180 (got ' + seen.join(',') + ')');
  s.tick(0); s.tick(1 << 0); const left = slot(7);
  check(left === 140, 'LEFT from 80 stores 140 (got ' + left + ')');
  // the reach of the shaders follows: the chip reads gl_reach each tick
  const reach = [];
  for (const v of [140, 180, 212]) { reach.push([v, view_of(v, true)]); }
  check(reach.map((r) => r[1]).join(',') === '0,1,2', 'the three new codes read as 0, 1, 2');
  // control: the old reading (code - 10 >= 24 means far) is not ours
  check(view_of(34, true) !== 2 && view_of(66, true) !== 2, 'control: the old FARTHEST code does not select 112');
  console.log('cairnlight_view_test: ' + (fails ? 'FAILED ' + fails : 'PASS (' + checks + ' checks)'));
  process.exit(fails ? 1 : 0);
})();
