#!/usr/bin/env node
// wildfire_karts_view_test.cjs <REPO> [module.js]
// WILDFIRE KARTS, what the player sees: the camera drives toward one thing of every kind (scenery, corner board, lantern, barrel, fire, rival, ball, briar,
// the gantry) on a straight and in a bend, slowly, at top speed and with a push, steering from side to side, and the thing's box on the screen is taken
// from the picture at every tick (wildfire_karts_bots/view.cjs draws it alone). What must hold, dy = 21280 / distance being the row of the distance:
//   size     width and height are c * dy with one c for the kind, within one pixel or 4 percent
//   step     from one tick to the next they never shrink, and never grow by more than the perspective says plus one pixel
//   foot     the last row of the thing is the row of its distance, within one pixel
//   middle   it stands at its lane between the road's edges (read from the picture of the road), within one pixel and a quarter (three roundings meet)
//   there    it is drawn at every tick until it has left the picture or passed the camera
// CONTROLS, which must fail: the rules of the first version put back one at a time (sizes in three steps; whole rows that end at distance 239;
// everything nearer than 239 left out; the middle off by the bend of one row).
// WK_SRC=<file> measures another copy of the game, WK_KINDS=tree,... only some kinds, WK_LIST=1 prints every run. ASCII only. Prints "wildfire_karts_view_test: PASS".
'use strict';
const fs = require('fs');
const path = require('path');
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
const { V, View, things, barrelX, roadEnds, CAMZ, HZ, ZK, SEG } = require(path.join(__dirname, 'wildfire_karts_bots', 'view.cjs'));
const SRC = require('./cart_text.cjs').readCartFile(process.env.WK_SRC || path.join(REPO, 'console', 'carts', 'wildfire_karts.ember'));

let failures = 0, checks = 0;
const check = (c, msg) => { checks++; if (!c) { failures++; console.log('FAIL ' + msg); } return !!c; };
const ONLY = (process.env.WK_KINDS || '').split(',').filter(Boolean);
const KINDS = [['cottage', 0], ['apple tree', 0], ['lantern post', 1], ['reeds', 1], ['pine', 2], ['bell', 2], ['burning tree', 3], ['basalt', 3],
  ['sign', 0], ['lantern', 1], ['barrel', 1], ['fire', 3], ['gantry', 0], ['kart', 2], ['ball', 0], ['briar', 3]].filter((k) => !ONLY.length || ONLY.includes(k[0]));
const SPEEDS = [[4.7, 900], [14, 3000], [17.4, 3000]];       // units a tick, and the distance the drive begins at

// the things of a kind on the straightest and in the most bent piece of road (the bend of the 1,200 units before the thing and of its own place)
function places(info, name) {
  if (['kart', 'ball', 'briar'].includes(name)) {
    const n = info.curve.length, bent = (s) => { let v = 0; for (let i = 0; i < 7; i++) v += Math.abs(info.curve[(s + n - i) % n]); return v; };
    let lo = 20, hi = 20;
    for (let s = 20; s < n; s++) { if (bent(s) < bent(lo)) lo = s; if (bent(s) > bent(hi)) hi = s; }
    return [lo, hi].map((s, i) => ({ kind: { kart: V.KART, ball: V.BALL, briar: V.BRIAR }[name], name, z: s * SEG + 77, lane: i ? -420 : 330, what: { kart: i ? 2 : 4, ball: 11, briar: 12 }[name] }));       // the two rivals with the thinnest tops
  }
  const l = info.things.filter((t) => t.name === name && Math.abs(t.lane) < 1700), n = info.curve.length;
  const bent = (t) => { let v = 0; for (let i = 0; i < 7; i++) v += Math.abs(info.curve[(Math.floor(t.z / SEG) + n - i) % n]); return v; };
  l.sort((a, b) => bent(a) - bent(b) || a.z - b.z);
  return l.length === 1 ? [l[0]] : [l[0], l[l.length - 1]];
}

// one drive toward the thing w: the samples {dy, z, box, mid} (mid = where its lane lies between the road's edges, null when the road's row is not in the picture)
function drive(S, w, speed, from) {
  const len = S.info.len, out = [];
  let rt = 0;
  if (w.kind === V.BARREL) while (barrelX(rt, w.phase) !== 0) rt++;
  if (w.kind === V.FIRE) while ((rt + w.phase) % 180 !== 150) rt++;
  const t = w.kind === V.LAMP ? ((32 - Math.trunc(w.lane / 80)) % 32) * 3 : 0;              // lanterns float up and down: at this tick this one is in the middle
  for (let i = 0, d = from; d > 30; i++, d = from - i * speed) {
    const cam = (((w.z - d) % len) + len) % len, pz = (cam + CAMZ) % len;
    const fine = Math.round(pz * 256) / 256, dist = ((w.z - fine + CAMZ) % len + len) % len;                          // the true distance, after the game's rounding of the place
    const o = { pz, px: Math.round(260 * Math.sin(i / 37)), t, rt, what: w.what, wz: w.z, wx: w.lane, kind: w.kind, lane: w.lane, dist };
    const box = S.box(o), dy = ZK / dist;
    let mid = null;
    if (dy >= 20 && dy < 88.5 && box.n > 0 && box.x0 > 0 && box.x1 < 159) {
      const fb = S.road(o), at = (r) => { const e = roadEnds(fb, HZ + r), half = Math.floor(r * 15 / 16), k = half + Math.floor(half / 8) + 1; return e[0] > 0 ? e[0] + k : (e[1] > 0 && e[1] < 159 ? e[1] + 1 - k : null); };
      const a = at(Math.floor(dy)), b = at(Math.floor(dy) + 1);
      if (a !== null && b !== null) mid = a + (b - a) * (dy - Math.floor(dy)) + w.lane * dy * 15 / 16000;
    }
    out.push({ dy, z: dist, box, mid, col: box.n ? 0 : column(S.info, fine - CAMZ, Math.trunc(o.px * 7 / 8), dist, w.lane) });
  }
  return out;
}
const whole = (s) => s.box.n > 0 && s.box.x0 > 0 && s.box.x1 < 159 && s.box.y0 > 0 && HZ + s.dy < 142.5;      // no side of it is cut by the picture's edge

// where lane l stands on the screen at distance z, worked out from the track alone: the bend added up in steps of 5 units (only to know whether a thing is still in the picture)
function column(info, cam, camx, z, l) {
  const sum = (to) => { let t = 0, o = 0; for (let u = 2.5; u < to; u += 5) { t += info.curve[Math.floor((((cam + u) % info.len) + info.len) % info.len / SEG)] * 5; o += t * 5; } return o / 5200; };
  return 80 + (sum(z) + sum(239) - camx + l) * (ZK / z) * 15 / 16000;
}

// everything the rules say about the drives of one kind: the worst of each, and how often a rule is broken
function judge(runs, name) {
  const fit = (val) => { let a = 0, b = 0; for (const r of runs) for (const s of r) if (whole(s) && val(s.box) >= 8) { a += val(s.box) * s.dy; b += s.dy * s.dy; } return b ? a / b : 0; };
  const W = (b) => b.x1 - b.x0 + 1, H = (b) => b.y1 - b.y0 + 1;
  const cw = fit(W), ch = fit(H);
  const r = { cw, ch, size: 0, bigger: 0, shrink: 0, jump: 0, foot: 0, middle: 0, gone: 0, n: 0, bad: 0, ticks: 0 };
  const over = (v, c) => { const e = Math.abs(v - c); return e / Math.max(1, 0.04 * c); };
  for (const run of runs) {
    for (let i = 0; i < run.length; i++) {
      const s = run[i], b = s.box, p = i ? run[i - 1] : null; let bad = false;
      r.ticks++;
      if (b.n === 0) {                                             // not drawn: is it still in the picture?
        const hw = cw * s.dy * 0.42, top = HZ + s.dy - ch * s.dy * (name === 'gantry' ? 1 : 0.88);      // a corner of a box may be empty: its middle part counts
        // the gantry is a frame: when its posts are out at the sides, only the beam (the upper 15 of its 114 parts) can still be seen, until it is over the top
        const seen = name === 'gantry' && s.col - hw < 13 && s.col + hw > 147 ? top + ch * s.dy * 15 / 114 > 3 : s.col + hw > 4 && s.col - hw < 156 && top < 140;
        if (s.z >= 45 && s.dy >= 6 && seen) { r.gone++; bad = true; }
      } else {
        r.n++;
        if (whole(s)) {
          for (const [v, c] of [[W(b), cw], [H(b), ch]]) { const e = over(v, c * s.dy); r.size = Math.max(r.size, e); r.bigger = Math.max(r.bigger, Math.abs(v - c * s.dy)); if (e > 1.001) bad = true; }
          const e = Math.abs(b.y1 - (HZ + s.dy)); r.foot = Math.max(r.foot, e); if (e > 1) bad = true;
          if (s.mid !== null) { const m = Math.abs((b.x0 + b.x1 + 1) / 2 - s.mid); r.middle = Math.max(r.middle, m); if (m > 1.25) bad = true; }
          if (p && whole(p)) for (const [val, c] of [[W, cw], [H, ch]]) {
            const g = val(b) - val(p.box), most = c * (s.dy - p.dy) + 1;
            if (g < 0) { r.shrink = Math.max(r.shrink, -g); bad = true; }
            if (g > most + 1e-6) { r.jump = Math.max(r.jump, g - most); bad = true; }
          }
        }
      }
      if (bad) r.bad++;
    }
  }
  return r;
}
const f1 = (v) => v.toFixed(1), pad = (s, n) => String(s).padEnd(n);
function measure(M, src, kinds, speeds, say) {
  const S = new View(M), all = {}; let track = -1;
  for (const [name, t] of kinds) {
    if (t !== track) { S.open(src, t); track = t; }
    const runs = [];
    for (const w of places(S.info, name)) for (const [v, from] of speeds) runs.push(drive(S, w, v, from));
    const r = all[name] = judge(runs, name);
    if (say) console.log(pad(name, 13) + 'c ' + r.cw.toFixed(2) + ' x ' + r.ch.toFixed(2) + '   off the perspective by ' + pad(f1(r.bigger) + ' px', 9) + 'shrinks ' + r.shrink + ' px, jumps ' + pad(f1(r.jump) + ' px', 9) + 'foot off ' + pad(f1(r.foot), 6) +
      'middle off ' + pad(f1(r.middle), 6) + 'missing ' + pad(r.gone, 5) + 'bad ticks ' + r.bad + ' of ' + r.ticks);
  }
  return all;
}

(async () => {
  const t0 = Date.now();
  const M = await require(MODULE)();
  const all = measure(M, SRC, KINDS, SPEEDS, true);
  for (const k of Object.keys(all)) {
    const r = all[k];
    check(r.n > 200, k + ': seen in ' + r.n + ' ticks');
    check(r.size <= 1.001, k + ': width and height follow the perspective within one pixel or 4 percent (worst ' + f1(r.bigger) + ' px)');
    check(r.shrink === 0 && r.jump === 0, k + ': grows without a jump and never shrinks (shrank by ' + r.shrink + ', jumped by ' + f1(r.jump) + ' px more than the perspective)');
    check(r.foot <= 1, k + ': stands on the row of its distance (worst ' + r.foot.toFixed(2) + ' px)');
    check(r.middle <= 1.25, k + ': keeps its place against the road (worst ' + r.middle.toFixed(2) + ' px)');
    check(r.gone === 0, k + ': stays until it has left the picture (missing in ' + r.gone + ' ticks)');
  }
  if (!ONLY.length && !process.env.WK_SRC) {
    // the controls: each puts one rule of the first version back and must break the rule named with it
    const one = (a, b) => { if (SRC.split(a).length !== 2) throw new Error('the control does not find: ' + a); return SRC.replace(a, b); };
    const ctl = [
      ['sizes in three steps', one('return ((v * row) / ROW_ME + 128) >> 8; }', 'let k: i64 = row >= 30 * 256 ? 40 : (row >= 16 * 256 ? 24 : 13); return (v * k) / ROW_ME; }'), (r) => r.size > 1.001 && r.jump > 0],
      ['whole rows', one('fn row_at(z: i64) -> i64 { return (ZK * 256 * ZF) / z; }', 'fn row_at(z: i64) -> i64 { return (z <= 239 * ZF ? 89 : ZK * ZF / z) * 256; }'), (r) => r.jump > 0 || r.shrink > 0 || r.size > 1.001],
      ['nothing nearer than 239', one('const Z_NEAR: i64 = 40 * 256;', 'const Z_NEAR: i64 = 239 * 256;'), (r) => r.gone > 0],
      ['a middle that forgets the bend between two rows', one('g_mid + ((bend_at(z) - g_side + l * 16) * row_at(z) * 15) / 256000; }', 'g_mid + ((bend_at(z + 60 * ZF) - g_side + l * 16) * row_at(z) * 15) / 256000; }'), (r) => r.middle > 1.25]
    ];
    for (const [what, src, broken] of ctl) {
      const r = measure(M, src, [['pine', 2], ['kart', 2]], [[14, 3000]], false), hit = Object.keys(r).filter((k) => broken(r[k]));
      check(hit.length > 0, 'CONTROL: ' + what + ' is noticed (' + Object.keys(r).map((k) => k + ' ' + r[k].bad + ' bad ticks').join(', ') + ')');
      console.log('control "' + what + '": ' + Object.keys(r).map((k) => k + ' ' + r[k].bad + ' bad ticks of ' + r[k].ticks).join(', ') + (hit.length ? ': FAILS, as it must' : ': passes (it must not)'));
    }
  }
  console.log('wildfire_karts_view_test: ' + checks + ' checks, ' + failures + ' failures, ' + ((Date.now() - t0) / 1000).toFixed(0) + ' s');
  console.log(failures ? 'wildfire_karts_view_test: FAIL' : 'wildfire_karts_view_test: PASS');
  process.exit(failures ? 1 : 0);
})().catch((e) => { console.log('FAIL ' + (e && e.stack || e)); process.exit(1); });
