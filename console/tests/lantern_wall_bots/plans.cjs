// plans.cjs - scripted defences for the Lantern Wall: a plan is a Dusk build list plus builds made at night when the glimmers allow.
// runNight() plays a night through the cart's own build, upgrade and step code (harness ops) and returns the outcome.
'use strict';
const fs = require('fs');
const path = require('path');
const lib = require('./lib.cjs');

const KIND = { arch: 1, chime: 2, glow: 3, nest: 4, hedge: 5, bram: 6, sap: 7, spring: 8 };
const cell = (x, y) => y * 10 + x;

async function openCart(root) {
  const S = await lib.open(path.join(root, 'web/console/ember_console.js'));
  const src = lib.instrument(fs.readFileSync(path.join(root, 'console/carts/lantern_wall.ember'), 'utf8'));
  S.start(src);
  return S;
}

// item: [cell, kind, level, aim]; "later" items are built (at the night's price) when affordable, in order, every 30 steps
function runNight(S, n, plan, opts) {
  const o = opts || {};
  S.setupNight(n, false); S.idle(1);
  if (o.scale && o.scale !== 100) S.scale(o.scale);
  return playPlan(S, plan);
}

// the night is already set up at Dusk (by setupNight or by the real menus): build, begin, and keep building as glimmers allow
function playPlan(S, plan) {
  const out = { built: [], refused: [] };
  if (plan.preBuilt) out.built = (plan.dusk || []).map((x) => x.slice());
  else for (const it of plan.dusk || []) { const r = S.build(it[0], it[1], it[2] || 1, it[3] || 0, true); if (r) out.refused.push([it, r]); else out.built.push(it.slice()); }
  if (!plan.noBegin) S.beginNight();
  const later = (plan.later || []).slice();
  let ph = 1, guard = 0;
  while (ph === 1 && guard++ < 400) {
    ph = S.steps(30);
    if (plan.hook) plan.hook(S, guard * 30);
    if (ph !== 1) break;
    while (later.length) {
      const it = later[0];
      const have = out.built.find((b) => b[0] === it[0]);
      const r = have ? S.upgrade(it[0]) : S.build(it[0], it[1], it[2] || 1, it[3] || 0, true);
      if (r === 0) { if (!have) out.built.push(it.slice()); if (have && (have[2] || 1) + 1 < (it[2] || 1)) { have[2] = (have[2] || 1) + 1; } else { later.shift(); } } else if (r === 1) break; else { later.shift(); }
    }
  }
  const s = S.st(0);
  out.win = s.win === 1; out.glow = s.glow; out.gold = s.gold; out.t = s.t; out.kills = s.kills; out.win2 = s.win; out.steps = guard * 30;
  return out;
}

module.exports = { KIND, cell, openCart, runNight, playPlan };

// ---- single-strategy controls (plan 4.6): every one of these must lose the nights it is meant to lose ----
const c10 = cell;
const MAPS = {
  0: { pads: [26, 47, 44, 24, 59, 66, 42, 63, 49], path: [18, 17, 16, 15, 25, 35, 36, 37, 38, 48, 58, 57, 56, 55, 54, 53, 52, 51, 61] },
  1: { pads: [14, 54, 23, 47, 27, 43, 22, 56, 16], path: [15, 25, 35, 45, 55, 38, 37, 36, 34, 33, 32, 31] },
  2: { pads: [], path: [] },
};
// the open court's floor, nearest the lantern first
const COURT = []; for (const x of [2, 3, 4, 5, 6, 7, 8, 1]) for (const y of [2, 5, 3, 4, 1, 6]) { if (x === 1 && y === 3) continue; COURT.push(c10(x, y)); }
MAPS[2].pads = COURT; MAPS[2].path = COURT;
const NMAP = [0, 0, 0, 1, 1, 2, 2, 2];
const BUDGET = [90, 110, 130, 150, 175, 190, 215, 240];
const BASE = [0, 30, 40, 50, 45, 8, 15, 12, 20];

// a plan that builds only `kind`, all at level 1 (or level 3 when `up`), on the map's pads or path as the kind allows, then more of the same as glimmers come in
function spam(n, kind, up) {
  const m = MAPS[NMAP[n]];
  const cells = kind <= 4 ? m.pads : m.path;
  const dusk = [], later = []; let gold = BUDGET[n];
  cells.forEach((cc, i) => {
    const it = [cc, kind, 1, i % 4];
    if (gold >= BASE[kind]) { dusk.push(it); gold -= BASE[kind]; } else later.push(it);
  });
  return { dusk, later };
}

module.exports.spam = spam;
module.exports.MAPS = MAPS;
