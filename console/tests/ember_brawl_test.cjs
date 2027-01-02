#!/usr/bin/env node
// ember_brawl_test.cjs <REPO> [module.js]
// EMBER BRAWL, the test set (design: docs/planning/design_EMBER_BRAWL.md, section 12):
//   1. the cart's step and the rival's head equal the model's (docs/planning/ember_brawl/brawl_model.cjs) at every tick: fighters, places, health, state,
//      move, the random state and the head's memory, over 25 pairs of fighters (and controls that must fail)
//   2. a bot that guards and strikes back (the model's `person`) wins the whole WARM ladder with every fighter, by buttons, from the title to the ending;
//      the save holds it
//   3. one button held or hammered, and each of the nine moves alone, for every fighter: no climb passes the third fight. CONTROL: with the rival's guard off
//      the second check fails
//   4. a signed blow shows its sign on the first tick of its wind-up, and on the WARM ladder none lands less than 18 ticks after it (chains left out)
//   5. every practice task can be done, with every fighter, by buttons
//   6. leave and go on: the step, the score and the records survive a restart; a ladder left asks first; 60,000 ticks of random buttons never trap and log
//      nothing, also from a damaged save
//   7. after the bell nothing counts: a flame on its way when the time runs out takes no health and no FLAWLESS; the second draw says whose round it is;
//      practice names the two buttons that are not a task (START leaves, SELECT skips), and they do that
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
const RAW = require('./cart_text.cjs').readCartFile(process.env.EB_SRC || path.join(REPO, 'console', 'carts', 'ember_brawl.ember'));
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
const A = 16, B = 32, L = 1, R = 2, U = 4, D = 8;
const M_TITLE = 0, M_PICK = 1, M_NEXT = 2, M_FIGHT = 3, M_POINTS = 4, M_WHY = 5, M_ENDING = 6, M_RECORDS = 7, M_HOW = 8, M_PRACTICE = 9;
const FS_INTRO = 0, FS_PLAY = 1, ST_BTN = 64;
// the model's view of the cart's fight: the dump as a model state, with the history of what can be seen kept by the model's own `note`
function mirror(st, c) {
  const g = st.g || (st.g = { hs: [], head0: -1, bot: null });
  g.f = c.f; g.lv = c.lv; g.tick = c.tick; g.r = c.r; g.stop = c.stop; g.clock = c.clock;
  for (const [k] of lib.SIDE) g[k] = [c.sides[0][k], c.sides[1][k]];
  g.hp = [c.sides[0].hp, c.sides[1].hp];
  if (g.hs.length === 0 || (c.fs === FS_INTRO && c.ft === 1)) { g.hs = []; for (let i = 0; i < 64; i++) g.hs.push(new Array(12).fill(0)); g.bot = null; }
  model.note(g);
  return g;
}
// what a hand does on the cards: A now and then; on the first question the second line (fight at once)
function menuMask(c, tick) {
  if (c.mode === M_TITLE && c.ask === 0 && tick % 12 === 3) return c.sel === 1 ? A : D;
  return tick % 12 === 0 ? A : 0;
}
const PERSON = { slow: 16, sees: 90, wrong: 8, strikes: 95, chain: 2, bold: 25, calm: 85 };
// a ladder by buttons from the title: `bot` plays the fights (a function of the model's view), the cards are answered with A. stop(c) ends it early.
// returns { fights: [{ step, won }], mode at the end, ticks, c }
function climb(S, f, bot, o) {
  const opt = Object.assign({ retries: true, maxTicks: 150000, stop: null }, o || {});
  const st = {}; let c = S.st(0), ticks = 0; const fights = []; let lastMode = c.mode;
  let wantPick = f;
  while (ticks < opt.maxTicks) {
    ticks++;
    let m = 0;
    if (c.mode === M_FIGHT) { const g = c.lite ? c.g : mirror(st, c); m = bot(g); }
    else if (c.mode === M_PICK) { m = c.me !== wantPick ? (ticks % 2 ? R : 0) : (ticks % 12 === 0 ? A : 0); }
    else m = menuMask(c, ticks);
    const prev = c;
    c = S.st(m);
    if (opt.onTick && !c.lite && c.mode === M_FIGHT) opt.onTick(prev, c);
    
    if (c.mode !== lastMode) {
      if (c.mode === M_POINTS) fights.push({ step: prev.step, won: true });
      if (c.mode === M_WHY) fights.push({ step: prev.step, won: false });
      lastMode = c.mode;
      if (c.mode === M_ENDING || (c.mode === M_WHY && !opt.retries)) break;
      if (opt.stop && opt.stop(c, fights)) break;
    }
  }
  return { fights, ticks, c };
}
function makeSigns() {
  const sg = { starts: 0, ok: 0, bad: [], byHow: [0, 0, 0, 0], hits: 0, minDelay: 999, minGrab: 999, last: {}, guardSeen: 0, guardBad: 0 };
  const onTick = (prev, c) => {
    if (c.fs !== FS_PLAY || !prev.sides) return;
    const r = c.sides[1], rp = prev.sides[1];
    if (r.nid !== rp.nid && r.st === 2) {
      const how = model.ROWS[c.f[1]][r.mv - 1][11], exp = how !== 0 && r.mv !== 5 && r.mv !== 6 ? how : -1;
      sg.starts++; if (c.sign === exp) sg.ok++; else if (sg.bad.length < 3) sg.bad.push(model.NAMES[c.f[1]] + ' move ' + r.mv + ' sign ' + c.sign + ' want ' + exp);
      if (exp >= 0) sg.byHow[how]++;
      sg.last[r.mv] = { tick: c.tick, grown: r.grown };
    }
    // the guard shows: the player holds away from the rival while the rival is in a move: the guard pose (6 standing, 7 low)
    const s0 = c.sides[0], away = s0.face > 0 ? 1 : 2;
    if (s0.st === 0 && r.st === 2 && (s0.pad & away) !== 0) { sg.guardSeen++; if (c.pose0 !== ((s0.pad & 8) ? 7 : 6)) { sg.guardBad++; if (sg.bad.length < 3) sg.bad.push('guard pose ' + c.pose0 + ' at tick ' + c.tick); } }
    for (const e of c.ev) if (e.k === 1 && e.a === 1 && c.heat === 0) {
      const how = model.ROWS[c.f[1]][e.w - 1][11]; if (how === 0 || e.w === 5 || e.w === 6) continue;
      const ls = sg.last[e.w]; if (!ls || ls.grown) continue;
      sg.hits++; sg.minDelay = Math.min(sg.minDelay, c.tick - ls.tick);
    }
  };
  // ---- 2. a whole ladder by buttons, with every fighter
  return { sg, onTick };
}

// practice with one fighter: the buttons of a hand that knows each task; returns { c, tasks, ticks }
function runPractice(S, src, f) {
  const chain = (g) => {
    const fw = g.x[1] > g.x[0] ? R : L, d = Math.abs(g.x[1] - g.x[0]) / 16;
    if (g.st[0] === 0) return d > 26 ? fw : (g.tick % 4 === 0 ? A : 0);
    if (g.st[0] === 2 && g.hit[0] > 0) return g.tick % 2 === 0 ? (g.mv[0] === 1 ? B : (fw | B)) : 0;
    return 0;
  };
  S.start(src, { saves: [], seed: 500 + f }); S.noDraw(false);
  const st = {}; let c = S.practice(f); let tasks = 0, ticks = 0, stuck = 0;
  const first = c.prk, mode = c.mode;
  while (c.prend === 0 && ticks < 40000) {
    ticks++;
    const g = mirror(st, c), k = c.prk, r = c.sides[1], fw = g.x[1] > g.x[0] ? R : L, bw = g.x[1] > g.x[0] ? L : R;
    let m = 0;
    if (k === 0) m = fw; else if (k === 1) m = model.only(1)(g); else if (k === 2) m = model.only(2)(g); else if (k === 3) m = model.only(4)(g); else if (k === 4) m = model.only(5)(g);
    else if (k === 5) m = Math.abs(g.x[1] - g.x[0]) / 16 > model.ROWS[g.f[0]][6][8] - 2 ? fw : (g.tick % 6 === 0 ? (A | B) : 0);
    else if (k === 6) m = model.only(8)(g); else if (k === 7) m = model.only(9)(g);
    else if (k === 8) m = r.st === 2 ? bw : 0; else if (k === 9) m = r.st === 2 ? (bw | D) : 0; else if (k === 10) m = r.st === 2 && r.t >= 20 ? U : 0;
    else if (k === 11) m = r.st === 2 && r.t >= 24 ? bw : 0; else m = chain(g);
    const before = c.prk;
    c = S.st(m);
    if (c.prk !== before || c.prend) { tasks++; stuck = 0; } else stuck++;
    if (stuck > 3000) break;
  }
  return { c, tasks, ticks, first, mode };
}
const mseed = (s) => { let x = s; return () => { x = (Math.imul(x, 1103515245) + 12345) >>> 0; return x >>> 8; }; };

(async () => {
  const M = await require(MODULE)();
  const S = new lib.Sess(M);
  S.start(SRC, { saves: [] });
  check(S.other.length === 0, 'the cart loads and the log is empty (' + S.other.slice(0, 2).join(' | ') + ')');

  if (want('rules')) {
    // ---- the rules of the package that a text can show
    const dir = path.join(REPO, 'console', 'carts', 'ember_brawl'), file = (n) => fs.readFileSync(path.join(dir, n), 'utf8').replace(/\/\/[^\n]*/g, '');
    check(!/\bg_pad\b|\bg_want\b|\bg_wantt\b|\bg_pa\b|\bg_pb\b|\bg_back\b|\bbtn\(|\bbtnp\(|\bpad_mask\b/.test(file('head.ember')), 'head.ember never names the pad, the presses, the guard clock or btn(): the rival cannot read the buttons');
    for (const n of ['fight.ember', 'head.ember', 'game.ember', 'render.ember', 'screens.ember', 'practice.ember', 'save.ember', 'main.ember']) check(!/\bcolor\(15\)|\bcls\(15\)/.test(file(n)), n + ' never sets colour 15 (it is Romi\'s)');
    const gen = require('child_process').execFileSync(process.execPath, [path.join(REPO, 'docs', 'planning', 'ember_brawl', 'brawl_model.cjs'), 'data'], { encoding: 'utf8' });
    check(gen === fs.readFileSync(path.join(dir, 'roster.ember'), 'utf8'), 'roster.ember is exactly the output of brawl_model.cjs data');
    const cs = fs.readFileSync(path.join(dir, 'colours.ember'), 'utf8'), firstPal = cs.indexOf('palette(');
    check(firstPal > 0 && cs.indexOf('fn pal_menu') >= 0 && cs.indexOf('fn pal_menu') < firstPal, 'the first palette( in colours.ember is the menu\'s');
    check(!/\blight\(/.test(RAW.replace(/\/\/[^\n]*/g, '')) && !/@shader/.test(RAW), 'no light plane and no shader in the game');
  }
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
    // the sign shown late (not before the sixth tick of a move) is found by the sign check; a throw task that cannot be done leaves practice stuck
    const lateSign = mutate('if (how != MID) { g_sign = how; g_sign_n = g_nid[1]; }', 'if (how != MID && g_t[1] >= 6) { g_sign = how; g_sign_n = g_nid[1]; }');
    S.start(lateSign, { saves: [], seed: 100 }); S.noDraw(true);
    const sh = makeSigns(); climb(S, 0, model.person(PERSON), { onTick: sh.onTick, retries: false, maxTicks: 9000 });
    check(sh.sg.starts > 5 && sh.sg.ok < sh.sg.starts, 'CONTROL: a sign shown from the sixth tick instead of the first is found (' + sh.sg.ok + ' of ' + sh.sg.starts + ' showed on the first tick)');
    const noGrab = runPractice(S, mutate('if (g_ev_k[i] == EV_GRAB && g_ev_a[i] == 0) { return true; }', 'if (g_ev_k[i] == EV_GRAB && g_ev_a[i] == 7) { return true; }'), 1);
    check(noGrab.c.prend === 0 && noGrab.c.prk === 5, 'CONTROL: a practice whose throw task cannot be done stays on task 6 (reached task ' + (noGrab.c.prk + 1) + ')');
    console.log('control: a late sign fails the sign check (' + sh.sg.ok + ' of ' + sh.sg.starts + '), a broken throw task leaves practice on task ' + (noGrab.c.prk + 1) + ', as they must');
    console.log('control: the comparison FAILS on a changed step at tick ' + a + ' and on a changed head at tick ' + b + ', as it must');
  }

  if (want('ladder') || want('signs')) {
    const { sg, onTick } = makeSigns();
    const out = [];
    for (let f = 0; f < 4; f++) {
      S.start(SRC, { saves: [], seed: 100 + f }); S.noDraw(true);
      const bot = model.person(PERSON);
      const r = climb(S, f, bot, { onTick });
      const sl = S.slots();
      const lost = r.fights.filter((x) => !x.won).length;
      check(r.c.mode === M_ENDING, 'fighter ' + model.NAMES[f] + ': the bot goes from the title to the ending (mode ' + r.c.mode + ' after ' + r.ticks + ' ticks, fights ' + r.fights.map((x) => (x.won ? 'W' : 'L')).join('') + ')');
      check(r.fights.filter((x) => x.won).length === 5, 'fighter ' + model.NAMES[f] + ': five fights won (' + r.fights.filter((x) => x.won).length + ')');
      check(sl[0] === 0x45424C && sl[1] === 1, 'the save has its magic');
      check(sl[8 + f * 4] === 6, 'the save holds the king beaten by ' + model.NAMES[f] + ' (step ' + sl[8 + f * 4] + ')');
      check(sl[8 + f * 4 + 1] > 1000, 'and a score (' + sl[8 + f * 4 + 1] + ')');
      check(sl[4] === 0 && (sl[2] & 1) === 1, 'no ladder is under way, the WILD ladder is open');
      check(S.other.length === 0, 'the ladder logged nothing (' + S.other.slice(0, 2).join(' | ') + ')');
      out.push(model.NAMES[f] + ' ' + r.fights.map((x) => (x.won ? 'W' : 'L')).join('') + ' ' + (r.ticks / 60 / 60).toFixed(1) + ' min score ' + sl[8 + f * 4 + 1]);
    }
    console.log('ladder: ' + out.join(' | '));
    check(sg.starts > 200 && sg.ok === sg.starts, 'every move the rival began showed the right sign on its first tick: ' + sg.ok + ' of ' + sg.starts + (sg.bad.length ? ' (' + sg.bad.join('; ') + ')' : ''));
    check(sg.byHow[1] > 5 && sg.byHow[2] > 5 && sg.byHow[3] > 5, 'all three signs were seen (low ' + sg.byHow[1] + ', above ' + sg.byHow[2] + ', grab ' + sg.byHow[3] + ')');
    check(sg.guardSeen > 30 && sg.guardBad === 0, 'the guard pose shows while the player holds away and the rival is in a move (' + sg.guardSeen + ' ticks seen, ' + sg.guardBad + ' wrong)');
    check(sg.hits > 5 && sg.minDelay >= 18, 'no signed blow landed less than 18 ticks after its sign on the WARM ladder (' + sg.hits + ' landed, the shortest after ' + sg.minDelay + ')');
  }

  if (want('oneb')) {
    // ---- 3. one button, and each of the nine moves alone: no climb passes the third fight. CONTROL: with the rival's guard off one of them does
    const simple = { 'stands there': () => 0, 'only LEFT': () => L, 'only RIGHT': () => R, 'only UP': () => U, 'only DOWN': () => D };
    let tick = 0; const mashA = () => (tick++ % 8 === 0 ? A : 0), mashB = () => (tick++ % 10 === 0 ? B : 0);
    const bots = [];
    for (const k of Object.keys(simple)) bots.push([k, simple[k], 1]);
    bots.push(['hammers A', mashA, 1], ['hammers B', mashB, 1]);
    for (let w = 1; w < 10; w++) bots.push(['walks, only ' + model.MOVE_NAMES[w], model.only(w), 2]);
    const worst = {};
    for (let f = 0; f < 4; f++) for (const [name, bot, lite] of bots) {
      S.start(SRC, { saves: [], seed: 300 + f }); S.noDraw(true); S.lite(lite === 1 ? 1 : 2); tick = 0;
      const r = climb(S, f, lite === 1 ? (() => bot()) : bot, { retries: false, maxTicks: 60000 });
      const won = r.fights.filter((x) => x.won).length;
      if (process.env.EB_V) console.log(model.NAMES[f], name, 'won', won, 'ticks', r.ticks);
      worst[name] = Math.max(worst[name] || 0, won);
      if (!check(won <= 2 && r.c.mode !== M_ENDING, model.NAMES[f] + ' ' + name + ' wins ' + won + ' fights (at most two)')) break;
    }
    console.log('one button or one move, most fights won over four fighters: ' + Object.keys(worst).map((k) => k + ' ' + worst[k]).join(', '));
    // the control: the rival never guards; some one-move climb passes the third fight, so the check above must fail
    let passed = null;
    for (let w = 1; w < 10 && !passed; w++) for (let f = 0; f < 4 && !passed; f++) {
      S.start(SRC, { saves: [], seed: 300 + f }); S.noDraw(true); S.lite(2); S.noGuard(true);
      const r = climb(S, f, model.only(w), { retries: false, maxTicks: 60000, stop: (c, fights) => fights.filter((x) => x.won).length >= 3 });
      if (r.fights.filter((x) => x.won).length >= 3) passed = model.NAMES[f] + ' with ' + model.MOVE_NAMES[w];
    }
    check(passed !== null, 'CONTROL: with the rival\'s guard off a one-move climb passes the third fight, so check 3 would fail (' + passed + ')');
    console.log('control: with the guard off ' + passed + ' passes three fights, the check "at most two" FAILS on it, as it must');
  }

  if (want('practice')) {
    // ---- 5. every practice task can be done, with every fighter
    for (let f = 0; f < 4; f++) {
      const res = runPractice(S, SRC, f);
      check(res.mode === M_PRACTICE && res.first === 0, 'practice with ' + model.NAMES[f] + ' starts on task 1');
      check(res.c.prend === 1 && res.tasks >= 13, 'every practice task is done with ' + model.NAMES[f] + ' (reached task ' + (res.c.prk + 1) + ', the card at the end: ' + res.c.prend + ', ' + res.ticks + ' ticks)');
      check(S.other.length === 0, 'practice logged nothing');
    }
  }

  if (want('leave')) {
    // ---- 6. leave and go on; random buttons; a damaged save
    const sumCheck = (v) => { let h = 4421n; for (let i = 0; i < 24; i++) h = ((h ^ BigInt(v[i] & 0x7fffffff)) * 16777619n) & 0x7fffffffn; return Number(h); };
    const asSave = (v) => { const b = v.slice(0, 25); b[0] = 0x45424C; b[1] = 1; b[24] = sumCheck(b); return b.map((x, i) => [i, x]); };
    // a ladder with FLINT: two fights won, the third begun; the console is switched off
    S.start(SRC, { saves: [], seed: 700 }); S.noDraw(true);
    const r = climb(S, 0, model.person(PERSON), { stop: (c, fights) => c.mode === M_NEXT && fights.length >= 2 });
    check(r.c.mode === M_NEXT && r.c.step === 2, 'two fights won: the card NEXT of the third (step ' + r.c.step + ')');
    const score2 = r.c.score;
    for (let i = 0; i < 40; i++) S.st(0);
    S.st(A); for (let i = 0; i < 20; i++) S.st(0);                                        // A: the third fight begins
    let sl = S.slots();
    check((sl[4] & 7) === 3 && (sl[4] >> 4) === 0, 'the save says: third step, FLINT (slot 4 = ' + sl[4] + ')');
    check(sl[5] === Math.floor(score2 / 2) && score2 > 0, 'its score is halved while the fight runs (' + sl[5] + ' of ' + score2 + '): a console switched off counts as a lost try');
    S.start(SRC, { saves: sl.map((v, i) => [i, v]), seed: 701 });
    let c = S.st(0); for (let i = 0; i < 20; i++) c = S.st(0);
    for (let i = 0; i < 4; i++) { c = S.st(A); for (let k = 0; k < 6; k++) c = S.st(0); if (c.mode === M_NEXT) break; }
    check(c.mode === M_NEXT && c.step === 2 && c.me === 0 && c.score === sl[5], 'GO ON on the title returns to the card NEXT of the third step with the saved score (mode ' + c.mode + ', step ' + c.step + ', score ' + c.score + ')');
    // a fight, START, B: the question; NO is preselected and leaves the ladder alone; YES leaves it
    S.st(A); for (let i = 0; i < 120; i++) c = S.st(0);
    check(c.mode === M_FIGHT, 'a fight is on');
    c = S.st(ST_BTN); c = S.st(0);
    check(c.pause === 1, 'START pauses the fight'); const hp = c.sides[0].hp, tk = c.tick;
    for (let i = 0; i < 30; i++) c = S.st(0);
    check(c.tick === tk, 'a paused fight stands still');
    c = S.st(B); c = S.st(0);
    check(c.asel === 0 && c.ask === 1, 'B asks LEAVE THE LADDER? with NO chosen');
    c = S.st(A); c = S.st(0);
    check(c.mode === M_FIGHT && c.ask === -1 && S.slots()[4] !== 0, 'NO leaves the ladder where it is');
    c = S.st(B); c = S.st(0); c = S.st(D); c = S.st(0); c = S.st(A); c = S.st(0); for (let i = 0; i < 4; i++) c = S.st(0);
    check(c.mode === M_TITLE && S.slots()[4] === 0 && S.slots()[5] === 0, 'YES leaves the ladder: back on the title, no ladder in the save');
    check(S.slots()[8] >= 3, 'and the step reached is kept in the records (' + S.slots()[8] + ')');
    check(S.other.length === 0, 'leaving logged nothing');
    // a damaged save: a wrong checksum, wrong fields with a right one
    const tryRandom = (saves, name, seed) => {
      S.start(SRC, { saves, seed }); S.noDraw(false);
      let x = seed * 7 + 1; const rn = () => { x = (Math.imul(x, 1103515245) + 12345) >>> 0; return x >>> 8; };
      let m = 0, n = 0; const modes = new Set();
      for (let i = 0; i < 60000; i++) { if (i % 3 === 0) m = rn() % 3 === 0 ? 0 : rn() % 256; const c = S.st(m & 0x3ff); modes.add(c.mode); n++; }
      check(S.other.length === 0, name + ': 60,000 ticks of random buttons log nothing (' + S.other.slice(0, 2).join(' | ') + ') and never trap; modes seen ' + [...modes].sort().join(','));
    };
    S.noDraw(false);
    tryRandom([], 'a fresh save', 1);
    const bad = new Array(25).fill(0); bad[0] = 0x45424C; bad[1] = 1; bad[4] = 99; bad[5] = 123456789; bad[8] = 77; bad[9] = -5; bad[3] = 9; bad[2] = 255;
    bad[24] = sumCheck(bad);
    S.start(SRC, { saves: bad.map((x, i) => [i, x]) }); S.noDraw(true);
    c = S.st(0); for (let i = 0; i < 5; i++) c = S.st(0);
    const sv = S.sv();
    check(sv[4] === 0 && sv[5] === 0 && sv[8] === 6 && sv[9] === 0 && sv[3] === 3, 'impossible numbers with a right checksum are put back into range (ladder ' + sv[4] + ', score ' + sv[5] + ', record ' + sv[8] + '/' + sv[9] + ', fighter ' + sv[3] + ')');
    tryRandom(bad.map((x, i) => [i, x]), 'a damaged save', 2);
    const wrong = new Array(25).fill(0); wrong[0] = 0x45424C; wrong[1] = 1; wrong[4] = 1 + 8; wrong[24] = 12345;
    tryRandom(wrong.map((x, i) => [i, x]), 'a save with a wrong checksum', 3);
    // the harness slots are never written
    check(S.slot(54) === 0 && S.slot(55) === 0 && S.slot(56) === 0 && S.slot(57) === 0, 'the cart never writes the harness slots');
  }

  if (want('bell')) {
    // ---- 7a. FLINT against WICK (step 2): the time runs out while WICK's flame flies at a FLINT who stands and has all health. The round is FLINT's, and
    // what lands after the bell takes nothing: the health stays, the round is FLAWLESS
    const full = (f) => model.STAT[f][0];
    const toFight = (step, seed, draw) => {
      S.start(SRC, { saves: [], seed }); S.noDraw(!draw); S.op(6, 0, step, 0);
      let c = S.st(0); for (let i = 0; i < 5; i++) c = S.st(0);
      c = S.st(A); for (let i = 0; i < 400 && !(c.mode === M_FIGHT && c.fs === FS_PLAY && c.ft >= 2); i++) c = S.st(0);
      return c;
    };
    let c = toFight(1, 800, false), flew = false;
    check(c.mode === M_FIGHT && c.fs === FS_PLAY && c.f[1] === 2, 'FLINT stands against WICK (rival ' + c.f[1] + ')');
    for (let i = 0; i < 3000 && !flew; i++) {
      c = S.st(0);
      if (c.fs !== FS_PLAY) { for (let k = 0; k < 400 && c.fs !== FS_PLAY; k++) c = S.st(0); continue; }
      // the flame is in the air, on its way to FLINT and still more than 30 pixels off, and FLINT stands
      const s1 = c.sides[1], s0 = c.sides[0], gap = Math.abs(s1.sx - s0.x) / 16;
      if (s1.sOn !== 0 && s1.smv === 8 && s0.st === 0 && s0.y === 0 && gap > 30 && gap < 90 && Math.sign(s1.svx) === Math.sign(s0.x - s1.sx)) flew = true;
    }
    check(flew, 'WICK let a flame fly at FLINT');
    S.bell(1, full(0), 1); c = S.st(0);
    check(c.fs === 3 && c.res === 1, 'the time ran out and the round is FLINT\'s (phase ' + c.fs + ', result ' + c.res + ')');
    let low = full(0), struck = 0;
    for (let i = 0; i < 128 && c.fs === 3; i++) { c = S.st(0); low = Math.min(low, c.sides[0].hp); for (const e of c.ev) if (e.k === 1 && e.a === 1) struck++; }
    check(low === full(0) && struck === 0, 'nothing lands after the bell: FLINT keeps all health (lowest ' + low + ' of ' + full(0) + ', blows that landed ' + struck + ')');
    for (let i = 0; i < 10 && c.rw0 === 0; i++) c = S.st(0);
    check(c.rw0 === 1 && c.ptf === 1, 'the round counts as FLAWLESS (rounds ' + c.rw0 + ', flawless ' + c.ptf + ')');
    // ---- 7b. two draws: the first says ONCE MORE and is played again, the second says that it is the rival's round, in other words than the first
    const band = () => { const fb = S.fb(); let h = 0; for (let y = 46; y < 64; y++) for (let x = 0; x < 160; x++) h = (Math.imul(h, 31) + fb[y * 160 + x]) | 0; return h; };
    c = toFight(0, 801, true);
    const draw = () => { S.bell(1, full(0), full(c.f[1])); c = S.st(0); for (let i = 0; i < 200 && !(c.fs === 3 && c.ft === 90); i++) c = S.st(0); return band(); };
    const b1 = draw();
    check(c.fs === 3 && c.res === 0, 'both have all health when the time runs out: a draw');
    for (let i = 0; i < 400 && !(c.fs === FS_PLAY && c.ft >= 2); i++) c = S.st(0);
    check(c.round === 1 && c.rw0 === 0 && c.rw1 === 0, 'the first draw is played again (round ' + c.round + ', ' + c.rw0 + ':' + c.rw1 + ')');
    const b2 = draw();
    check(c.fs === 3 && c.res === 0, 'a second draw');
    check(b1 !== b2, 'the second draw does not say ONCE MORE again: its words are other words');
    for (let i = 0; i < 400 && !(c.fs === FS_PLAY && c.ft >= 2); i++) c = S.st(0);
    check(c.round === 2 && c.rw0 === 0 && c.rw1 === 1, 'and the round is the rival\'s (round ' + c.round + ', ' + c.rw0 + ':' + c.rw1 + ')');
    // ---- 7c. practice: the head of the screen is a dark strip with words (START: LEAVE, SELECT: SKIP); SELECT skips a task, START leaves
    // (practice is opened from the title, by buttons: the logo stood where the strip is, and nothing of it may be left)
    S.start(SRC, { saves: [], seed: 802 }); S.noDraw(false);
    c = S.st(0); for (let i = 0; i < 20; i++) c = S.st(0);
    c = S.st(A); c = S.st(0); c = S.st(0);
    check(c.ask === 0 && c.asel === 0, 'the first A on a new save asks FIRST TIME HERE? with PRACTICE chosen');
    c = S.st(A); for (let i = 0; i < 10; i++) c = S.st(0);
    check(c.mode === M_PRACTICE && c.prk === 0, 'A opens practice on task 1');
    const fb = S.fb(); let words = 0, other = 0;
    for (let i = 0; i < 18 * 160; i++) { if (fb[i] === 6) words++; else if (fb[i] !== 0) other++; }
    check(words >= 60 && other === 0, 'practice shows a dark strip with words at the head of the screen (' + words + ' pixels of words, ' + other + ' of something else)');
    c = S.st(128); c = S.st(0);
    check(c.mode === M_PRACTICE && c.prk === 1, 'SELECT skips a task (task ' + (c.prk + 1) + ')');
    c = S.st(ST_BTN); c = S.st(0);
    check(c.mode === M_TITLE, 'START leaves practice (mode ' + c.mode + ')');
    check(S.other.length === 0, 'the bell, the draws and practice logged nothing');
  }

  console.log('checks ' + checks + ', failures ' + failures + ', ' + ((Date.now() - t0) / 1000).toFixed(1) + ' s');
  if (failures === 0) console.log('ember_brawl_test: PASS');
  process.exit(failures === 0 ? 0 : 1);
})().catch((e) => { console.log('FAIL ' + (e && e.stack || e)); process.exit(1); });
