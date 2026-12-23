#!/usr/bin/env node
// cairnlight_caps_test.cjs <REPO> <module.js>
// What pad_caps() tells CAIRNLIGHT decides its layout. A touch screen alone (512), and a touch screen with a mouse beside it (768: a tablet
// with a mouse, a pen reported as a fine pointer) must both stay on the D-pad layout, because the touch shell sends buttons and never stick
// values: UP walks and A mines (it does not jump). Control: the old rule (any mouse bit means sticks) leaves 768 unable to walk. ASCII only.
// Prints "cairnlight_caps_test: PASS".
'use strict';
const path = require('path');
const L = require('./cairnlight_lib.cjs');
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
let checks = 0, fails = 0;
const check = (ok, name) => { checks++; if (!ok) { fails++; console.log('FAIL ' + name); } else console.log('ok ' + name); };

async function run(src, caps) {
  const M = await L.openModule(MODULE);
  const s = new L.Sess(M);
  M._ec_set_pad_caps(caps);
  s.start(L.instrument(src, 1));
  let st = s.tick(0);
  while (st.mode === 0) { M._ec_set_pad_caps(caps); st = s.tick(0); }
  s.cmd(2); st = s.tick(0);
  s.cmd(8, 60, 0, 68); const q = s.tick(0).extra;
  s.cmd(1, Math.round(60.5 * 256), (q[1] + 1) * 256, Math.round(68.5 * 256), 0, 0); st = s.tick(0);
  for (let i = 0; i < 12; i++) st = s.tick(0);
  const a = [st.px, st.pz];
  for (let i = 0; i < 90; i++) { M._ec_set_pad_caps(caps); st = s.tick(1 << 2); }   // D-pad up held
  const moved = Math.hypot(st.px - a[0], st.pz - a[1]) / 256;
  const j0 = st.jumps;
  for (let i = 0; i < 60; i++) { M._ec_set_pad_caps(caps); st = s.tick(1 << 4); }   // A held: mines on the D-pad layout, jumps on the sticks one
  return { moved, jumps: st.jumps - j0, macts: st.macts };
}
(async () => {
  const src = L.cartSource(REPO);
  for (const caps of [512, 768]) {
    const r = await run(src, caps);
    console.log('caps', caps, JSON.stringify(r));
    check(r.moved > 3, 'caps ' + caps + ': the D-pad walks (' + r.moved.toFixed(2) + ' blocks)');
    check(r.jumps === 0, 'caps ' + caps + ': A does not jump (' + r.jumps + ' jumps)');
  }
  const old = "if ((g_caps & (1 | 2 | 128)) != 0 || ((g_caps & 256) != 0 && (g_caps & 512) == 0)) { g_stk = 1; }";
  if (src.split(old).length !== 2) throw new Error('control: the layout rule is not in the bundle once');
  const r0 = await run(src.replace(old, "if ((g_caps & (1 | 2 | 128 | 256)) != 0) { g_stk = 1; }"), 768);
  console.log('control (old rule) caps 768', JSON.stringify(r0));
  check(r0.moved < 1 && r0.jumps > 0, 'control: with the old rule a touch screen with a mouse cannot walk and A jumps');
  const r1 = await run(src, 384);
  check(r1.moved < 1, 'a keyboard and a mouse (the sticks layout) does not walk with the D-pad: the layout still switches (' + r1.moved.toFixed(2) + ')');
  console.log(fails ? 'cairnlight_caps_test: FAIL (' + fails + ' of ' + checks + ')' : 'cairnlight_caps_test: PASS (' + checks + ' checks)');
  process.exit(fails ? 1 : 0);
})().catch((e) => { console.error(e); process.exit(1); });
