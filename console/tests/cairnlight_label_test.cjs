#!/usr/bin/env node
// cairnlight_label_test.cjs <REPO> <module.js>   (CART_FILE=path runs another bundled cart)
// The label of the selected thing above the bar (hand.ember draw_label): for two seconds after a change it says what the thing is for (item_use) where that fits the width,
// else the button's short hint; then it is the name alone. The plate under it is wider with the long text. CONTROL: a cart where the longer text never fits must fail.
// ASCII only. Prints "cairnlight_label_test: PASS".
'use strict';
const fs = require('fs');
const path = require('path');
const L = require('./cairnlight_lib.cjs');
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
let failures = 0;
const check = (c, msg) => { if (!c) { failures++; console.log('FAIL ' + msg); } else console.log('ok   ' + msg); return !!c; };
const SRC = L.instrument(process.env.CART_FILE ? fs.readFileSync(process.env.CART_FILE, 'utf8') : L.cartSource(REPO), 0);
const C_NIGHT = 1;
(async () => {
  const M = await L.openModule(MODULE);
  const s = new L.Sess(M);
  s.start(SRC, 42);
  let st = s.tick(0);
  while (st.mode === 0) st = s.tick(0);
  s.cmd(2); s.tick(0); s.cmd(46, 0); s.tick(0);
  // slot 0 cinderwood (use text fits), slot 1 rimekale leaf (name and use together are too wide), slot 2 empty
  s.cmd(4, 0, 6, 9); s.tick(0); s.cmd(4, 1, 66, 4); s.tick(0);
  s.cmd(1, Math.round(62.5 * 256), Math.round(17 * 256), Math.round(70.5 * 256), 0, 0); s.tick(0);
  const plate = () => {   // the dark plate's extent in rows 110..119
    const fb = s.fb(); let x0 = 999, x1 = -1;
    for (let y = 110; y < 120; y++) for (let x = 0; x < 160; x++) if ((fb[y * 160 + x] & 15) === C_NIGHT) { x0 = Math.min(x0, x); x1 = Math.max(x1, x); }
    return x1 < 0 ? 0 : x1 - x0 + 1;
  };
  const peek = () => { s.cmd(86); return s.tick(0).extra; };
  const sel = (n) => { s.cmd(6, n); s.tick(0); s.tick(0); };
  sel(1); sel(0);
  let e = peek();
  const wLong = plate();
  check(e[0] === 1 && e[1] > 100 && e[1] <= 120, 'label: after a change the label is bright for two seconds and says what cinderwood is for (long ' + e[0] + ', ' + e[1] + ' ticks left)');
  for (let i = 0; i < 90; i++) s.tick(0);
  e = peek();
  check(e[1] > 0 && e[1] < 40, 'label: it is still bright after a second and a half (' + e[1] + ' ticks left)');
  for (let i = 0; i < 40; i++) s.tick(0);
  e = peek();
  const wDim = plate();
  check(e[1] === 0 && wDim > 0 && wLong > wDim + 20, 'label: after the two seconds the name is alone on a narrower plate (' + wLong + ' then ' + wDim + ' wide)');
  sel(1);
  e = peek();
  console.log('  rimekale plate ' + plate());
  check(e[0] === 0 && e[1] > 100, 'label: rimekale leaf, whose long text does not fit, keeps the short hint (long ' + e[0] + ')');
  if (failures) { console.log('cairnlight_label_test: ' + failures + ' FAILED'); process.exit(1); }
  console.log('cairnlight_label_test: PASS');
})().catch((e) => { console.error(e); process.exit(1); });
