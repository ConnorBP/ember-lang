#!/usr/bin/env node
// ember_brawl_test.cjs <REPO> [module.js]
// EMBER BRAWL, the test set (design: docs/planning/design_EMBER_BRAWL.md, section 12):
//   1. the cart's step and the rival's head equal the model's (docs/planning/ember_brawl/brawl_model.cjs) at every tick: fighters, places, health, state,
//      move, the random state and the head's memory, over 25 pairs of fighters
// EB_ONLY=a,b runs only those sections. ASCII only. Prints "ember_brawl_test: PASS".
'use strict';
const fs = require('fs');
const path = require('path');
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
const lib = require(path.join(__dirname, 'ember_brawl_bots', 'lib.cjs'));
const model = require(path.join(REPO, 'docs', 'planning', 'ember_brawl', 'brawl_model.cjs'));

const WANT = (process.env.EB_ONLY || '').split(',').filter(Boolean);
const want = (n) => WANT.length === 0 || WANT.includes(n);
let failures = 0, checks = 0;
const check = (c, msg) => { checks++; if (!c) { failures++; console.log('FAIL ' + msg); } return !!c; };
const t0 = Date.now();
const RAW = fs.readFileSync(process.env.EB_SRC || path.join(REPO, 'console', 'carts', 'ember_brawl.ember'), 'utf8');
const SRC = lib.instrument(RAW);

// the first difference between the cart's dump and the model's state, or null
function diff(c, g) {
  const one = (k, a, b) => (a !== b ? k + ': cart ' + a + ', model ' + b : null);
  for (const k of ['tick', 'r', 'clock', 'stop', 'fresh', 'best']) { const d = one(k, c[k], g[k]); if (d) return d; }
  for (let i = 0; i < 5; i++) { const d = one('took' + i, c.took[i], g.took[i]); if (d) return d; }
  for (let p = 0; p < 2; p++) {
    for (const [k] of lib.SIDE) { const d = one('side ' + p + ' ' + k, c.sides[p][k], g[k][p]); if (d) return d; }
    for (let i = 0; i < 10; i++) { const d = one('side ' + p + ' mem' + i, c.sides[p].mem[i], g.aMem[p][i]); if (d) return d; }
  }
  return null;
}
const mseed = (s) => { let x = s; return () => { x = (Math.imul(x, 1103515245) + 12345) >>> 0; return x >>> 8; }; };

(async () => {
  const M = await require(MODULE)();
  const S = new lib.Sess(M);
  S.start(SRC, { saves: [] });
  check(S.other.length === 0, 'the cart loads and the log is empty (' + S.other.slice(0, 2).join(' | ') + ')');

  if (want('step')) {
    // ---- 1a. step with scripted buttons on both sides: 25 pairs, 3,000 ticks each; a new round whenever one is over
    let bad = 0, ticks = 0;
    const seen = { mv: new Set(), st: new Set() };
    for (let a = 0; a < 5; a++) for (let b = 0; b < 5; b++) {
      const seed = a * 5 + b + 1, level = (a + b) % 8, rn = mseed(seed * 77);
      S.start(SRC, { saves: [] });
      const g = model.fight(a, b, level, seed);
      let c = S.fight(a, b, level, seed, -1), d = diff(c, g);
      check(d === null, 'step ' + a + ' v ' + b + ': the start differs (' + d + ')');
      let m0 = 0, m1 = 0, hold = 0;
      for (let i = 0; i < 3000 && bad < 3; i++) {
        if (hold-- <= 0) { hold = 3 + rn() % 12; m0 = rn() % 64; m1 = rn() % 64; if (rn() % 3 === 0) { m0 &= ~(1 | 2); m0 |= (rn() % 2) ? 1 : 2; } }
        if (i % 7 === 0) { m0 |= model.A | model.B; }
        model.step(g, m0, m1); model.note(g); g.ev.length = 0;
        c = S.stepRaw(m0, m1); ticks++;
        for (const p of [0, 1]) { seen.mv.add(g.mv[p] + 10 * g.f[p]); seen.st.add(g.st[p]); }
        d = diff(c, g);
        if (d !== null) { bad++; console.log('FAIL step ' + a + ' v ' + b + ' tick ' + g.tick + ': ' + d); break; }
        if (g.hp[0] <= 0 || g.hp[1] <= 0 || g.clock <= 0) { model.start(g); c = S.round(); d = diff(c, g); if (d !== null) { bad++; console.log('FAIL round start ' + a + ' v ' + b + ': ' + d); break; } }
      }
    }
    check(bad === 0, 'the cart\'s step equals the model\'s over 25 pairs (' + ticks + ' ticks)');
    check(seen.st.size >= 10, 'the buttons reached ' + seen.st.size + ' of 12 states');
    check(S.other.length === 0, 'step logged nothing');
  }
  if (want('head')) {
    // ---- 1b. both sides led by heads: the 25 pairs at every level; the random state is compared at every tick
    let bad = 0, ticks = 0;
    for (let a = 0; a < 5; a++) for (let b = 0; b < 5; b++) for (const level of [(a + b) % 8, (a * 3 + b + 4) % 8]) {
      const seed = a * 5 + b + 1 + level * 100;
      S.start(SRC, { saves: [] });
      const g = model.fight(a, b, level, seed, { head0: level });
      let c = S.fight(a, b, level, seed, level), d = diff(c, g);
      check(d === null, 'head ' + a + ' v ' + b + ': the start differs (' + d + ')');
      for (let i = 0; i < 3000; i++) {
        const m0 = model.head(g, 0, level), m1 = model.head(g, 1, level);
        model.step(g, m0, m1); model.note(g); g.ev.length = 0;
        c = S.stepHeads(); ticks++;
        d = diff(c, g);
        if (d === null && (c.m0 !== m0 || c.m1 !== m1)) d = 'buttons: cart ' + c.m0 + '/' + c.m1 + ', model ' + m0 + '/' + m1;
        if (d !== null) { bad++; console.log('FAIL head ' + a + ' v ' + b + ' level ' + level + ' tick ' + g.tick + ': ' + d); break; }
        if (g.hp[0] <= 0 || g.hp[1] <= 0 || g.clock <= 0) { model.start(g); c = S.round(); d = diff(c, g); if (d !== null) { bad++; console.log('FAIL round start: ' + d); break; } }
      }
    }
    check(bad === 0, 'the cart\'s head equals the model\'s over 50 fights of heads (' + ticks + ' ticks)');
    check(S.other.length === 0, 'head logged nothing');
  }

  if (want('control')) {
    // ---- 1c. CONTROLS: a one-number change in the cart's step (a blow that lands stops both for one tick longer) and in the head (a rest 1
    // tick longer) must be seen by the same comparison. Each is run and must fail.
    const mutate = (from, to) => { if (!RAW.includes(from)) throw new Error('control: cannot find ' + from); return lib.instrument(RAW.replace(from, to)); };
    const first = (src, heads) => {
      S.start(src, { saves: [] });
      const g = model.fight(1, 3, 3, 5, heads ? { head0: 3 } : {}), rn = mseed(9);
      S.fight(1, 3, 3, 5, heads ? 3 : -1);
      let m0 = 0, m1 = 0;
      for (let i = 0; i < 2500; i++) {
        if (heads) { const a = model.head(g, 0, 3), b = model.head(g, 1, 3); model.step(g, a, b); model.note(g); g.ev.length = 0; if (diff(S.stepHeads(), g)) return g.tick; }
        else {
          if (i % 9 === 0) { m0 = rn() % 64; m1 = rn() % 64; }
          model.step(g, m0, m1); model.note(g); g.ev.length = 0; if (diff(S.stepRaw(m0, m1), g)) return g.tick;
        }
        if (g.hp[0] <= 0 || g.hp[1] <= 0 || g.clock <= 0) { model.start(g); S.round(); }
      }
      return 0;
    };
    const a = first(mutate('g_stop = STOP[w]; f_ev', 'g_stop = STOP[w] + 1; f_ev'), false);
    const b = first(mutate('g_await[p] = pause + f_rnd(pause);', 'g_await[p] = pause + f_rnd(pause) + 1;'), true);
    check(a > 0, 'CONTROL: a blow that stops both for one tick longer is found by the step comparison (first difference at tick ' + a + ')');
    check(b > 0, 'CONTROL: a rest of the head one tick longer is found by the head comparison (first difference at tick ' + b + ')');
    console.log('control: the comparison FAILS on a changed step at tick ' + a + ' and on a changed head at tick ' + b + ', as it must');
  }

  console.log('checks ' + checks + ', failures ' + failures + ', ' + ((Date.now() - t0) / 1000).toFixed(1) + ' s');
  if (failures === 0) console.log('ember_brawl_test: PASS');
  process.exit(failures === 0 ? 0 : 1);
})().catch((e) => { console.log('FAIL ' + (e && e.stack || e)); process.exit(1); });
