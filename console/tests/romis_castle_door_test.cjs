#!/usr/bin/env node
// romis_castle_door_test.cjs <REPO> [module.js]
// The walk the Banner Hall key sends every player on (draft 3 review): in at H3's west door, RIGHT to the locked arch, UP with the key. The second Rattlepot
// (column 14) used to hop at ~tick 38, land at x ~80 just as a walker arrived and cost a heart in 30 of 30 runs (a death at one heart). It now starts at column 18,
// east of the arch, so a walker to the arch is past it (it is still two tiles from a player at the east end); the pots stay real foes. Replayed from the Great Hall with the user's save slots, foes in, at 1 and at 5 hearts, for start delays
// 0..24 ticks (how long the player waits before walking), three players:
//   run    walks RIGHT and presses UP a third of the ticks once at the arch;
//   hold   walks RIGHT and holds UP the whole time once at the arch (nobody is hit standing at the arch pressing UP);
//   pause  walks RIGHT but stands still while a Rattlepot 40..90 px ahead is mid-hop, then goes on.
// Checks: no heart lost and no death before the door opens, and none between the door opening and the heart (the reward) being taken; the door opens and the
// heart is taken in every run; control: the same replay on a bundle with the old position (column 14) loses a heart in at least 20 of the runs.
// Information: a player who dawdles 28 or more ticks at the west door is landed on by the FIRST pot (column 5), a foe that is meant to be fought.
// ASCII only. Prints "romis_castle_door_test: PASS".
'use strict';
const fs = require('fs');
const path = require('path');
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
const BOTS = path.join(REPO, 'console', 'tests', 'romis_castle_bots');
const lib = require(path.join(BOTS, 'lib.cjs'));
const { R, U } = lib;
const bundle = fs.readFileSync(path.join(REPO, 'console', 'carts', 'romis_castle.ember'), 'utf8');
const withOp13 = (src) => lib.instrument(src).replace('    } else if (op == 12) {', '    } else if (op == 13) {\n        g_hub_hp = load(55);\n        tracen(g_hub_hp);\n    } else if (op == 12) {');
const NEW_LINE = '    6, EK_POT, 18, 14, 24,';
if (!bundle.includes(NEW_LINE)) throw new Error('the second Rattlepot line is not in the bundle');
const OLD = bundle.replace(NEW_LINE, '    6, EK_POT, 14, 14, 24,');
if (OLD === bundle) throw new Error('the control bundle edit did not apply');
const INSTR = withOp13(bundle), INSTR_OLD = withOp13(OLD);
const BIT = (v, n) => (v >> n) & 1;
let fails = 0;
const check = (ok, msg) => { if (!ok) fails++; console.log((ok ? 'ok   ' : 'FAIL ') + msg); };

(async () => {
  const S = new lib.Sess(await require(MODULE)());
  // one replay: returns {hp0, dead, opened, got, lostPre, lostPost}
  const run = (instr, hp, delay, policy) => {
    // five hearts is the user's save: 3 plus two hearts in the position slot (593 in the device save); one heart is set by the harness op 13
    S.start(instr, { saves: lib.validBlock({ 1: (1 << 10) | 3 | (1 << 19) | (3 << 21), 2: 593 }) });
    S.idle(4); S.st(lib.A); S.idle(70);
    let s = S.tp(4, 146, 120);
    if (hp === 1) { S.setSlot(54, 13); S.setSlot(55, hp); S.tick(0); S.setSlot(54, 0); S.setSlot(55, 0); }
    s = S.st(0);
    const hp0 = s.hp; let opened = -1, got = -1, lostPre = 0, lostPost = 0, prev = s, tEnter = -1;
    for (let t = 0; t < 900; t++) {
      let m = 0;
      const px = s.x >> 8;
      if (s.room === 4) m = R;
      else if (opened < 0) {
        if (tEnter < 0) tEnter = t;
        if (t < tEnter + delay) m = 0;
        else if (px >= 128) m = (policy === 'hold' || t % 6 < 2) ? U : 0;
        else {
          m = R;
          if (policy === 'pause') {
            for (let i = 0; i < 6; i++) {
              if (s['e' + i + 'k'] !== 8 || s['e' + i + 'z'] === 0) continue;
              const d = s['e' + i + 'x'] - px;
              if (d >= 40 && d < 90) m = 0;
            }
          }
        }
      }
      s = S.st(m);
      if (s.mode !== 1 || s.fade > 0) return { hp0, dead: true, opened, got, lostPre, lostPost };
      if (s.hp < prev.hp) { if (opened < 0) lostPre++; else lostPost++; }
      if (opened < 0 && BIT(S.slot(1), 20)) opened = t;
      if (opened >= 0 && got < 0 && BIT(S.slot(4), 2)) { got = t; break; }
      prev = s;
    }
    return { hp0, dead: false, opened, got, lostPre, lostPost };
  };
  const DELAYS = []; for (let d = 0; d <= 24; d += 2) DELAYS.push(d);
  const sweep = (instr, hp, policy) => {
    const o = { n: 0, hurt: 0, dead: 0, post: 0, unfinished: 0, hp0: -1 };
    for (const d of DELAYS) {
      const r = run(instr, hp, d, policy); o.n++; o.hp0 = r.hp0;
      if (r.dead) o.dead++; if (r.lostPre) o.hurt++; if (r.lostPost) o.post++; if (!r.dead && r.got < 0) o.unfinished++;
    }
    return o;
  };
  let ctlRuns = 0, ctlHurt = 0;
  for (const hp of [1, 5]) for (const policy of ['run', 'hold', 'pause']) {
    const o = sweep(INSTR, hp, policy);
    check(o.hp0 === hp, 'hearts at the start are ' + hp + ' (' + o.hp0 + ')');
    check(o.hurt === 0 && o.dead === 0 && o.post === 0 && o.unfinished === 0,
      hp + ' heart(s), ' + policy + ': ' + o.n + ' start delays 0..24, no heart lost on the way to the door, at it or to the reward, door opened and heart taken in all (hurt ' + o.hurt + ', dead ' + o.dead + ', after open ' + o.post + ', unfinished ' + o.unfinished + ')');
    const c = sweep(INSTR_OLD, hp, policy);
    ctlRuns += c.n; ctlHurt += c.hurt + c.dead;
    console.log('     control (second pot at column 14): ' + hp + ' heart(s), ' + policy + ': hurt ' + c.hurt + ' of ' + c.n + ', dead ' + c.dead);
  }
  check(ctlHurt >= 20, 'control: the old position loses a heart in ' + ctlHurt + ' of ' + ctlRuns + ' runs (at least 20), so the checks above fail on the old position');
  let dh = 0, dn = 0;
  for (let d = 28; d <= 60; d += 8) { const r = run(INSTR, 5, d, 'run'); dn++; if (r.lostPre) dh++; }
  console.log('info: a player who waits 28..60 ticks at the west door is landed on by the first pot in ' + dh + ' of ' + dn + ' runs');
  console.log(fails ? 'romis_castle_door_test: FAIL (' + fails + ')' : 'romis_castle_door_test: PASS');
  process.exit(fails ? 1 : 0);
})();
