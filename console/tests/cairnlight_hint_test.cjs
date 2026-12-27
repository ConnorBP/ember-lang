#!/usr/bin/env node
// cairnlight_hint_test.cjs <REPO> <module.js>
// The panel with the controls at the start of play (hud.ember draw_move_hint): for every set of controls (keyboard, sticks, D-pad, touch pad) its four lines lie inside the
// panel with a free row between each line and the border, and nothing is drawn over the border. The panel is found in the picture (its border is the colour 5 along x 6).
// CONTROL: a panel that is too short for its lines (the old fault: the fourth line touched the lower edge) must fail. ASCII only. Prints "cairnlight_hint_test: PASS".
'use strict';
const path = require('path');
const L = require('./cairnlight_lib.cjs');
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
let fails = 0, checks = 0;
const check = (ok, name) => { checks++; if (!ok) { fails++; console.log('FAIL ' + name); } else console.log('ok   ' + name); return !!ok; };
const LINE = 5, PANEL = 1;
async function shoot(src, caps) {
  const M = await L.openModule(MODULE);
  const s = new L.Sess(M);
  M._ec_set_pad_caps(caps);
  s.start(L.instrument(src, 1));
  let st = s.tick(0);
  while (st.mode === 0) { M._ec_set_pad_caps(caps); st = s.tick(0); }
  s.cmd(2); s.tick(0); s.cmd(46, 1); s.tick(0);
  M._ec_set_pad_caps(caps); s.tick(0); M._ec_set_pad_caps(caps); s.tick(0);
  return s.fb();
}
// -> { top, bottom, text rows, margin ok, border clean }
function measure(fb) {
  let y0 = 80, y1 = 80;   // the border's left edge is the run of colour 5 along x 6 through row 80
  if (fb[80 * 160 + 6] !== LINE) return { found: false };
  while (y0 > 0 && fb[(y0 - 1) * 160 + 6] === LINE) y0--;
  while (y1 < 119 && fb[(y1 + 1) * 160 + 6] === LINE) y1++;
  if (y1 - y0 < 20) return { found: false };
  let borderClean = true, marginTop = true, marginBottom = true, textRows = 0;
  for (let x = 6; x <= 153; x++) { if (fb[y0 * 160 + x] !== LINE || fb[y1 * 160 + x] !== LINE) borderClean = false; }
  for (let x = 7; x <= 152; x++) { if (fb[(y0 + 1) * 160 + x] !== PANEL) marginTop = false; if (fb[(y1 - 1) * 160 + x] !== PANEL) marginBottom = false; }
  for (let y = y0 + 1; y < y1; y++) { let t = false; for (let x = 8; x <= 151; x++) if (fb[y * 160 + x] !== PANEL) t = true; if (t) textRows++; }
  const cross = fb[72 * 160 + 80] === 7 && fb[71 * 160 + 80] === 7 && y0 > 74;   // the crosshair's middle shows above the panel
  return { found: true, cross, y0, y1, borderClean, marginTop, marginBottom, textRows };
}
(async () => {
  const src = L.cartSource(REPO);
  const sets = [['keyboard', 128 | 256], ['sticks', 1], ['d-pad', 0], ['touch pad', 512]];
  for (const [name, caps] of sets) {
    const m = measure(await shoot(src, caps));
    console.log(name, JSON.stringify(m));
    check(m.found && m.cross && m.borderClean && m.marginTop && m.marginBottom && m.textRows >= 24, name + ': the four lines lie inside the panel, a free row on both sides, the border whole');
  }
  const bad = "panel(6, 75, 148, 35);";
  if (src.split(bad).length !== 2) throw new Error('control: the panel call is not in the bundle once');
  const m0 = measure(await shoot(src.replace(bad, "panel(6, 75, 148, 29);"), 128 | 256));
  check(!(m0.found && m0.borderClean && m0.marginTop && m0.marginBottom), 'control: a panel too short for its lines must fail (' + JSON.stringify(m0) + ')');
  if (fails) { console.log('cairnlight_hint_test: ' + fails + ' FAILED'); process.exit(1); }
  console.log('cairnlight_hint_test: PASS (' + checks + ' checks)');
})().catch((e) => { console.error(e); process.exit(1); });
