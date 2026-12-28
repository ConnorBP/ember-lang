#!/usr/bin/env node
// lantern_cross_river_test.cjs <REPO> [module.js] [--cart FILE] [--quick]
// LANTERN CROSS is fair to a person: he sees which half is the road and which the river, he can land and ride, one push is one hop.
//   1. the picture: the road is light earth and holds none of the water's colours, the river is dark water and holds none of the earth
//   2. landing: on every kind of platform in every row he lives wherever any part of him touches it, is carried along and drawn in; beside it he
//      drowns, with water between him and it
//   3. one push is one hop: the pushes of a stick up to 30 degrees askew with 3 % of noise, of a D-pad under a thumb that rolls to a side, and of
//      a finger on glass; a held direction hops once; quick taps all count; a tap in the air does not carry him off the first platform
//   4. the last hop: a dark shrine takes him, a lit one and a pillar leave him on his log
//   5. dives: none in the first row on stage 1, one from stage 2; every dive is announced for more than a second
//   6. the players (lantern_cross_bots/player.cjs): of 200 lives on stage 1 a clean hand brings 90 % to the top, a sloppy stick 60 %, a rolling
//      D-pad and a finger 60 % of 100; and the later stages are harder
//   7. he is told: what each half wants in the first two crossings, and what took his life the first two times of each kind
// Each part has a control: the rule taken out of the game's text fails it. --cart FILE runs another text of the game (no controls then).
// ASCII only. Prints "lantern_cross_river_test: PASS".
'use strict';
const fs = require('fs');
const path = require('path');
const args = process.argv.slice(2).filter((a, i, all) => !a.startsWith('--') && all[i - 1] !== '--cart');
const REPO = path.resolve(args[0] || '.');
const MODULE = path.resolve(args[1] || path.join(REPO, 'web', 'console', 'ember_console.js'));
const CART = process.argv.includes('--cart') ? process.argv[process.argv.indexOf('--cart') + 1] : null;
const QUICK = process.argv.includes('--quick');
const H = require(path.join(REPO, 'console', 'tests', 'scoreboards', 'harness.cjs'));
const L = require(path.join(REPO, 'console', 'tests', 'showcase_lib.cjs'));
const P = require(path.join(REPO, 'console', 'tests', 'lantern_cross_bots', 'player.cjs'));
const { BTN } = L;
const FP = 256, K_LOG = 3, K_TURTLE = 4;

let failures = 0, checks = 0;
const check = (c, msg) => { checks++; if (!c) { failures++; console.log('FAIL ' + msg); } return !!c; };
const SRC = CART ? fs.readFileSync(CART, 'utf8') : H.readCart(REPO, 'lantern_cross');
// the game's text with one rule changed, for a control
function changed(...pairs) {
  let s = SRC;
  for (const [a, b] of pairs) { if (s.split(a).length !== 2) throw new Error('the game has no single "' + a + '"'); s = s.replace(a, b); }
  return s;
}
const F = P.folds(REPO);
const HANDS = { stick: { fold: F.fold }, dpad: {}, touch: { touchBits: F.touch } };
const HANDS_BEFORE = { stick: { fold: F.foldBefore }, dpad: {}, touch: { touchBits: F.touchBefore } };

// a game that takes orders on the right stick, which the game itself does not read: (offset, row) puts the frog on row's first whole platform at
// that offset from its left edge, one tick before the landing of a hop; (n, 100) empties the lanes and puts him on row n; (n, 101) puts him on row
// n and leaves the lanes
const PLACE = ` let zr: i64 = stick(1, 1); let zo: i64 = stick(1, 0);
    if (g_scene == 1 && zr >= 100) { if (zr == 100) { clear(g_entities); } g_row = zo; g_fx = 80 * FP; g_hop_t = 0; g_die_t = 0; g_time = MAX_STAGE_TIME; }
    if (g_scene == 1 && zr > 0 && zr < 11) {
        for (let mut q: i64 = 0; q < g_entities.len; q += 1) {
            let en: Marsh::Entity = g_entities[q];
            if (g_zp < 0 && en.row == zr && (en.kind == K_LOG || (en.kind == K_TURTLE && turtle_state(en.phase) == 0 && (g_tick_count + en.phase) % 240 < 90)) && en.x > 14 * FP && en.x + en.w * FP < 146 * FP) {
                g_zp = q; g_row = zr; g_max_row = zr; g_die_t = 0; g_fx = en.x + en.vx + zo * FP; g_hop_t = 1; g_hop_from_y = row_y(zr + 1) * FP; g_hop_from_x = g_fx; g_hop_to_x = g_fx; g_hop_to_y = row_y(zr) * FP;
            }
        }
    }
    if (zr == 0) { g_zp = -1; }`;
const openPlace = (M, src, stage, more) => {
  const g = P.open(M, H, L, Object.assign({ root: REPO, src, stage, seed: 3, extra: 'global g_zp: i64 = -1;\n', inject: PLACE, more: { placed: 'g_zp' } }, more || {}));
  g.run(3, 0); g.press(BTN.A, 3);
  return g;
};

// ---- 2: where may he land ----
function landing(M, src, stage) {
  const g = openPlace(M, src, stage), out = [];
  for (const row of [4, 3, 2, 1]) {
    const r = { row, w: 0, kind: 0, alive: [], beside: [], rode: true, seated: true };
    for (let off = -9; off <= 58; off++) {
      let k = 0, s = null;
      while (s === null && k++ < 1200) { const q = g.tick(0, [0, 0, off, row]); if (q.placed >= 0) s = q; }
      if (!s) { check(false, 'row ' + row + ' has a platform in the picture'); break; }
      const e = P.entities(s).filter((q) => q.row === row && (q.kind === K_LOG || q.kind === K_TURTLE) && q.st !== 2).sort((a, b) => Math.abs(s.fx / FP - a.x - a.w / 2) - Math.abs(s.fx / FP - b.x - b.w / 2))[0];
      r.w = e.w; r.kind = e.kind;
      if (off > e.w + 8) { g.run(1, 0); continue; }            // the next platform of the row is near there
      const alive = s.die === 0;
      (alive ? r.alive : r.beside).push(off);
      if (alive) {
        const x0 = s.fx / FP - e.x, e0 = e.x;
        s = g.run(12, 0);
        const e1 = P.entities(s).find((q) => q.i === e.i);
        const x1 = s.fx / FP - e1.x;
        if (s.die !== 0 || Math.abs(e1.x - e0) < 2 || Math.abs(x1 - x0) > 12.5) r.rode = false;                  // carried along with it
        if (x1 < 2.5 || x1 > e.w - 2.5) r.seated = false;                                                           // and drawn in from the edge
      }
      g.run(2, 0);
      for (let q = 0; q < 60 && g.last.die > 0; q++) g.tick(0);
    }
    out.push(r);
  }
  return out;
}

// ---- 3: hops of one push, on the empty road ----
function pushes(M, src, hands, set, n) {
  const g = openPlace(M, src, 1), R = P.rng(31), dirs = ['U', 'L', 'D', 'R'];
  g.tick(0, [0, 0, 8, 100]);
  g.tick(0);
  let wrong = 0;
  for (let i = 0; i < n; i++) {
    const d = dirs[i % 4];
    const x0 = g.last.fx, r0 = g.last.row;
    for (const k of P.press(hands, d, R, set)) g.tick(k.bits, k.axes);
    const s = g.run(16, 0);
    const dx = Math.round((s.fx - x0) / FP), dr = s.row - r0;
    const want = { U: [0, -1], D: [0, 1], L: [-16, 0], R: [16, 0] }[d];
    if (dx !== want[0] || dr !== want[1]) wrong++;
    g.tick(0, [0, 0, 8, 100]); g.tick(0);
  }
  return wrong;
}

(async () => {
  const t0 = Date.now();
  const M = await H.openModule(MODULE);
  const part = (n) => console.log('  part ' + n + ' at ' + ((Date.now() - t0) / 1000).toFixed(1) + ' s');

  // ---- 1. the picture ----
  const share = (fb, y0, y1, set) => { let n = 0; for (let y = y0; y < y1; y++) for (let x = 0; x < 160; x++) if (set.includes(fb[y * 160 + x])) n++; return n / ((y1 - y0) * 160); };
  const WATER = [1, 2, 3, 4], EARTH = [9, 10];
  const look = (src) => {
    const g = P.open(M, H, L, { root: REPO, src, draw: true, seed: 3 });
    M._ec_shade_host(0);
    g.run(3, 0); g.press(BTN.A, 60);
    const o = { roadEarth: 1, roadWater: 0, riverWater: 1, riverEarth: 0 };
    for (let i = 0; i < 6; i++) {
      g.run(25, 0);
      const fb = g.fb();
      o.roadEarth = Math.min(o.roadEarth, share(fb, 87, 129, EARTH)); o.roadWater = Math.max(o.roadWater, share(fb, 87, 129, WATER));
      o.riverWater = Math.min(o.riverWater, share(fb, 26, 70, WATER)); o.riverEarth = Math.max(o.riverEarth, share(fb, 26, 70, [10]));
    }
    return o;
  };
  const pct = (o) => Object.entries(o).map(([k, v]) => k + ' ' + (100 * v).toFixed(0) + '%').join(', ');
  const LOOKS = (o) => o.roadEarth > 0.55 && o.roadWater < 0.08 && o.riverWater > 0.5 && o.riverEarth < 0.1;
  const lk = look(SRC);
  check(LOOKS(lk), 'the road is earth and the river is water (' + pct(lk) + ')');
  if (!CART) {
    const c = look(changed(['    // packed earth, lighter than anything in the river\n    light(58);\n    color(10);', '    light(58);\n    color(1);']));
    check(!LOOKS(c), 'control: a road in the colour of deep water is found (' + pct(c) + ')');
  }
  part(1);

  // ---- 2. landing and riding ----
  for (const stage of QUICK ? [1] : [1, 3]) {
    for (const r of landing(M, SRC, stage)) {
      const name = 'stage ' + stage + ', row ' + r.row + ' (' + (r.kind === K_LOG ? 'log' : 'turtles') + ', ' + r.w + ' wide)';
      const a = Math.min(...r.alive), b = Math.max(...r.alive);
      check(a <= -5 && b >= r.w + 4 && r.alive.length === b - a + 1, name + ': he lives wherever he touches it (offsets ' + a + ' to ' + b + ')');
      check(a >= -5 && b <= r.w + 5 && r.beside.length >= 6, name + ': beside it he drowns, and there is water between them');
      check(r.rode, name + ': it carries him along');
      check(r.seated, name + ': half beside it he is drawn onto it');
    }
  }
  if (!CART) {
    const c = landing(M, changed(['const FROG_REACH: i64 = 5;', 'const FROG_REACH: i64 = 0;']), 1);
    check(c.every((r) => Math.min(...r.alive) > -5), 'control: without the reach a frog who touches the platform drowns');
  }
  part(2);

  // ---- 3. one push is one hop ----
  const NP = QUICK ? 60 : 200;
  const NAIVE = CART ? null : changed(['    if (g_push_t >= ROLL_TICKS || away >= AWAY_TICKS) {', '    if (true) {'], ['    let by_stick: bool = !pad && abs_i64(sx) != abs_i64(sy);', '    let by_stick: bool = false && !pad;']);
  for (const h of ['stick', 'dpad', 'touch']) {
    const n = pushes(M, SRC, h, HANDS[h], NP);
    check(n <= NP * 0.03, h + ': one push is one hop, the way it was meant (' + n + ' of ' + NP + ' went wrong)');
    if (h !== 'touch') { const o = pushes(M, SRC, h, HANDS_BEFORE[h], NP); check(o <= NP * 0.03, h + ': also on a console with the old folding (' + o + ' of ' + NP + ')'); }
    if (NAIVE) { const c = pushes(M, NAIVE, h, HANDS_BEFORE[h], NP); check(c >= NP * 0.08, 'control: ' + h + ', every press a hop: ' + c + ' of ' + NP + ' go wrong'); }
  }
  {
    const g = openPlace(M, SRC, 1);
    g.tick(0, [0, 0, 9, 100]); g.tick(0);
    let s = g.run(120, BTN.U);
    check(s.row === 8, 'a direction held for two seconds is one hop (row ' + s.row + ')');
    s = g.run(10, 0);
    g.tick(0, [0, 0, 10, 100]); g.run(4, 0);
    for (let i = 0; i < 4; i++) { g.run(3, BTN.U); g.run(5, 0); }           // eight ticks from press to press: as fast as a thumb can
    s = g.run(10, 0);
    check(s.row === 6, 'four quick taps are four hops (row ' + s.row + ')');
    g.tick(0, [0, 0, 9, 100]); g.run(4, 0);
    const x0 = g.last.fx;
    g.run(4, BTN.U); g.run(2, 0); g.run(4, BTN.R);
    s = g.run(12, 0);
    check(s.row === 8 && s.fx - x0 === 16 * FP, 'UP and then, let go, RIGHT are two hops');
    // W A S D are a stick as well as buttons: W, then D while W is still down, then D alone
    g.tick(0, [0, 0, 9, 100]); g.run(4, 0);
    const x2 = g.last.fx;
    g.run(12, BTN.U, [0, -127, 0, 0]); g.run(12, BTN.U | BTN.R, [127, -127, 0, 0]); g.run(30, BTN.R, [127, 0, 0, 0]);
    s = g.run(10, 0);
    check(s.row === 8 && s.fx - x2 === 16 * FP, 'W and then D are two hops, and letting W go is none (row ' + s.row + ', ' + (s.fx - x2) / FP + ' pixels)');
    g.tick(0, [0, 0, 9, 100]); g.run(4, 0);
    const x1 = g.last.fx;
    g.tick(BTN.R); g.run(5, BTN.R | BTN.U);
    s = g.run(12, 0);
    check(s.row === 8 && s.fx === x1, 'a thumb that comes down on the side of UP goes UP (row ' + s.row + ')');
    g.tick(0, [0, 0, 9, 100]); g.run(4, 0);
    const x3 = g.last.fx;
    g.tick(BTN.R, [60, -50, 0, 0]); g.run(30, BTN.U, [30, -120, 0, 0]);
    s = g.run(10, 0);
    check(s.row === 8 && s.fx === x3, 'so does a stick, once, however long it is held (row ' + s.row + ')');
  }
  {
    // a second tap while he flies to the first platform or has only just landed, 4 to 11 ticks after the first
    const tapped = (src) => {
      const g = openPlace(M, src, 1);
      let off = 0;
      for (let gap = 4; gap <= 11; gap++) {
        g.tick(0, [0, 0, 5, 101]);
        const near = (e) => { const x = e.x + e.w / 2 - 2.5; return e.row === 4 && Math.abs(x - 80) < 4; };          // the middle of a group comes under him
        for (let k = 0; k < 1500 && !P.entities(g.last).some(near); k++) g.tick(0);
        g.run(2, BTN.U); g.run(gap - 2, 0); g.run(2, BTN.U);
        const s = g.run(14, 0);
        if (s.row !== 4 || s.die !== 0) off++;
        for (let q = 0; q < 60 && g.last.die > 0; q++) g.tick(0);
      }
      return off;
    };
    const n = tapped(SRC);
    check(n === 0, 'a second tap on the way to the first platform does not carry him off it (' + n + ' of 8)');
    if (!CART) {
      const c = tapped(changed(['    if (g_hop_t <= EARLY_TICKS && !onto_water) { g_next_dir = d; }', '    g_next_dir = d;'], ['const SETTLE_TICKS: i64 = 6;', 'const SETTLE_TICKS: i64 = 0;']));
      check(c >= 4, 'control: with every tap kept it does (' + c + ' of 8)');
    }
  }
  part(3);

  // ---- 4. the last hop ----
  {
    // he rides the first log of row 1 until its middle is `dx` beside shrine i, and hops UP; shrine 1 is lit
    const last = (src, i, dx, lit, off) => {
      const set = lit ? ' g_shrines[' + lit + '] = 1;' : '';
      const g = openPlace(M, src, 1, { inject: PLACE + set });
      let s = null, guard = 0;
      do {
        let k = 0; s = null;
        while (s === null && k++ < 1200) { const q = g.tick(0, [0, 0, off || 18, 1]); if (q.placed >= 0) s = q; }
        while (s && s.die === 0 && s.row === 1 && Math.abs(s.fx / FP - (16 + i * 32 + dx)) > 1 && s.fx / FP < 146) s = g.tick(0);
      } while (Math.abs(s.fx / FP - (16 + i * 32 + dx)) > 1 && guard++ < 20);
      const score = s.score;
      g.run(3, BTN.U);
      s = g.run(20, 0);
      return { alive: s.die === 0 && s.lives === 3, row: s.row, paid: s.score - score };
    };
    const into = last(SRC, 2, 6, 0);
    check(into.row === 10 && into.paid > 100, 'a dark shrine takes him, also a little beside its middle (row ' + into.row + ', ' + into.paid + ' points)');
    for (const [dx, off] of [[0, 18], [11, 7], [-11, 30]]) {
      const full = last(SRC, 2, dx, 2, off);
      check(full.alive && full.row === 1, 'at a lit shrine (' + dx + ' beside its middle) he stays on his log and lives (row ' + full.row + (full.alive ? '' : ', dead') + ')');
    }
    const wall = last(SRC, 2, 16, 0);
    check(wall.alive && wall.row === 1, 'under a pillar he stays on his log and lives (row ' + wall.row + (wall.alive ? '' : ', dead') + ')');
  }
  part(4);

  // ---- 5. dives ----
  {
    const dives = (src, stage) => {
      const g = P.open(M, H, L, { root: REPO, src, stage, seed: 3 });
      g.run(3, 0); g.press(BTN.A, 3);
      const n = {}, warned = {}, w = { rows: {}, shortest: 999 };
      for (let i = 0; i < 1500; i++) {
        const s = g.tick(0);
        for (const e of P.entities(s)) {
          if (e.kind !== K_TURTLE) continue;
          if (e.st === 1) warned[e.i] = (warned[e.i] || 0) + 1;
          if (e.st === 2 && n[e.i] !== 2) { w.rows[e.row] = (w.rows[e.row] || 0) + 1; if (n[e.i] !== undefined && i > 330) w.shortest = Math.min(w.shortest, warned[e.i] || 0); }
          if (e.st !== 1) warned[e.i] = 0;
          n[e.i] = e.st;
        }
      }
      return w;
    };
    const d1 = dives(SRC, 1), d2 = dives(SRC, 2), d3 = dives(SRC, 3);
    check(!d1.rows[4] && d1.rows[2] > 0, 'stage 1: no dive in the first row, one group dives in row 2 (' + JSON.stringify(d1.rows) + ')');
    check(d2.rows[4] > 0 && d3.rows[4] > d2.rows[4], 'from stage 2 the first row dives, from stage 3 more of it (' + JSON.stringify(d2.rows) + ', ' + JSON.stringify(d3.rows) + ')');
    check(Math.min(d1.shortest, d2.shortest, d3.shortest) >= 60, 'every dive is announced for a second or more (' + d1.shortest + ' ticks)');
  }
  part(5);

  // ---- 6. the players ----
  {
    const N = QUICK ? 60 : 200;
    const top = (src, hands, set, n, stage, more) => { const r = P.play(M, H, L, Object.assign({ root: REPO, src, hands, tries: n, seed: 5, stage, look: 'eyes' }, set, more || {})); return Object.assign(r, { pc: 100 * r.tops / r.tries }); };
    const tell = (r) => r.pc.toFixed(0) + ' % of ' + r.tries + ', ' + Object.entries(r.deaths).map(([k, v]) => k + ' ' + v).join(', ');
    const clean = top(SRC, 'clean', {}, N, 1);
    check(clean.pc >= 90, 'a clean hand reaches the top (' + tell(clean) + ')');
    const stick = top(SRC, 'stick', HANDS.stick, N, 1);
    check(stick.pc >= 60, 'a sloppy stick reaches the top (' + tell(stick) + ')');
    const pad = top(SRC, 'dpad', {}, N / 2, 1), glass = top(SRC, 'touch', HANDS.touch, N / 2, 1);
    check(pad.pc >= 60 && glass.pc >= 60, 'a rolling D-pad and a finger too (' + tell(pad) + '; ' + tell(glass) + ')');
    check(clean.doubles + stick.doubles <= 4, 'and no push of theirs is two hops (' + clean.doubles + ', ' + stick.doubles + ')');
    if (NAIVE) { const c = top(NAIVE, 'stick', HANDS_BEFORE.stick, N / 2, 1); check(c.pc < 45, 'control: every press a hop, the old folding: the sloppy stick (' + tell(c) + ')'); }
    const s3 = top(SRC, 'clean', {}, N / 2, 3), s6 = top(SRC, 'clean', {}, N / 2, 6);
    check(s3.pc < clean.pc - 5 && s6.pc < s3.pc - 5 && s6.pc > 1, 'the later stages are harder: stage 1 ' + clean.pc.toFixed(0) + ' %, stage 3 ' + s3.pc.toFixed(0) + ' %, stage 6 ' + s6.pc.toFixed(0) + ' %');
    console.log('    clean ' + tell(clean) + '\n    stick ' + tell(stick) + '\n    dpad ' + tell(pad) + '\n    touch ' + tell(glass));
  }
  part(6);

  // ---- 7. he is told ----
  if (!CART) {
    const g = P.open(M, H, L, { root: REPO, seed: 3, stage: 1, inject: ' if (stick(1, 1) == 7) { lose_life(stick(1, 0)); }', more: { told: 'g_tell_t', why: 'g_why', cross: 'g_crossings' } });
    g.run(3, 0); g.press(BTN.A, 3);
    check(g.last.cross === 0, 'the first crossing of a run is number 0');
    const told = [];
    for (let i = 0; i < 3; i++) { const s = g.tick(0, [0, 0, 1, 7]); told.push(s.told > 0 && s.why === 1); g.run(200, 0); }
    check(told.join() === 'true,true,false', 'what took his life is said the first two times (' + told + ')');
    check(g.tick(0, [0, 0, 0, 7]).told > 0, 'and another cause is told anew');
    check(g.last.cross >= 2, 'the crossings are counted (' + g.last.cross + ')');
    // the hint is in the picture: the words stand beside him on the start bank in the first crossing, and not in the third
    const lit = (n) => { const q = P.open(M, H, L, { root: REPO, seed: 3, stage: 1, draw: true, inject: ' if (stick(1, 1) == 7) { g_crossings = ' + n + '; }' }); q.run(3, 0); q.press(BTN.A, 2); q.tick(0, [0, 0, 0, 7]); q.run(3, 0); return share(q.fb(), 133, 143, [15]); };
    const h0 = lit(0), h2 = lit(2);
    check(h0 > h2 + 0.03, 'the first crossing says what the road wants, the third does not (' + (100 * h0).toFixed(1) + ' %, ' + (100 * h2).toFixed(1) + ' % of bright letters)');
  }
  part(7);
  console.log(checks + ' checks, ' + failures + ' failed, ' + ((Date.now() - t0) / 1000).toFixed(1) + ' s');
  console.log('lantern_cross_river_test: ' + (failures ? 'FAIL' : 'PASS'));
  process.exit(failures ? 1 : 0);
})().catch((e) => { console.error(e); process.exit(2); });
