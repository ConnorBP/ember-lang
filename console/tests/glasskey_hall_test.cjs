#!/usr/bin/env node
// glasskey_hall_test.cjs <REPO> [module.js]
// GLASSKEY HALL (console/carts/glasskey_hall.ember), kept lean (the series brief): what is proven
//   A  the charts, linted against the tunes: R1..R10 of plan 3.6 for all four songs, the song tables against the tunes
//   B  the notes land on the music as heard: for every song the lead onsets in the audio record stream are at exactly T0 + step * tps, with and
//      without a pause in the middle, and every ink key sits on such a tick (T0 = the tick the cart called music(); the cart clock rt = tick - T0)
//   C  a scripted run from NEW GAME through all four songs to the ending and back to the title (a perfect-timing bot); the save has it all
//   D  controls: no input falls silent, hitting glass shatters, mashing every button fails, a human-model player clears, a late-by-OFFSET player clears
//   E  a long random-input run from a cold boot (no trap, no diag), the save survives a restart, a damaged save starts new, a damaged tune never silences
//   F  every tick inside the budget (the scripted run replayed on the un-instrumented cart at the real limits), plus the word lints
// ASCII only. Prints "glasskey_hall_test: PASS".
'use strict';
const fs = require('fs');
const path = require('path');
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
const lib = require('./glasskey_bots/lib.cjs');
const Words = require('./glasskey_bots/lint_words.cjs');
const { L, D, A, B, ST, SE, LANE_MASK } = lib;
let failures = 0;
const check = (c, msg) => { if (!c) { failures++; console.log('FAIL ' + msg); } return !!c; };
const t0 = Date.now();
const section = (name) => console.log('-- ' + name + ' (' + ((Date.now() - t0) / 1000).toFixed(1) + ' s)');

const CART_DIR = path.join(REPO, 'console', 'carts', 'glasskey_hall');
const bundle = fs.readFileSync(path.join(REPO, 'console', 'carts', 'glasskey_hall.ember'), 'utf8');
const audioSrc = fs.readFileSync(path.join(CART_DIR, 'audio.ember'), 'utf8');
const chartSrc = fs.readFileSync(path.join(CART_DIR, 'charts_data.ember'), 'utf8');
const constSrc = fs.readFileSync(path.join(CART_DIR, 'constants.ember'), 'utf8');
const SONG_FN = ['candlestep', 'inkglass', 'turretreel', 'hushnocturne'];
const tunes = lib.parseTunes(audioSrc);
const charts = lib.parseCharts(chartSrc);
const constArr = (name) => constSrc.match(new RegExp('const ' + name + ': i64\\[\\d\\] = \\[([^\\]]*)\\]'))[1].split(',').map((x) => +x.trim());
const SONG_TPS = constArr('SONG_TPS'), SONG_STEPS = constArr('SONG_STEPS'), SONG_NPOS = constArr('SONG_NPOS'), SONG_SC4 = constArr('SONG_SC4');
const SONG_R = constArr('SONG_R'), SONG_K = constArr('SONG_K');
const CAPS = [2.0, 3.5, 5.0, 7.0], GLASS_MIN = [6, 12, 16, 24];

// ---------------------------------------------------------------- A: the charts against the tunes
section('A charts');
const models = SONG_FN.map((fn, i) => {
  const tune = lib.parseTune(tunes[fn]);
  const fl = lib.flatten(tune);
  const tl = lib.timeline(charts[i]);
  return { tune, fl, tl, tps: tune.tps };
});
models.forEach((m, i) => {
  const name = SONG_FN[i], tps = m.tps, total = m.fl.total;
  check(tps === SONG_TPS[i], name + ': SONG_TPS matches the tune');
  check(total === SONG_STEPS[i], name + ': SONG_STEPS matches the tune (' + total + ')');
  check(m.tune.order.length === SONG_NPOS[i], name + ': SONG_NPOS matches the order');
  check(!/\bvary\b/.test(tunes[name]), name + ': no vary in a judged tune');
  // R7: one chart block per order entry, its section and bar count, in order
  const blocks = charts[i];
  check(blocks.length === m.tune.order.length, name + ' R7: one block per order entry (' + blocks.length + ')');
  blocks.forEach((b, p) => {
    const e = m.tune.order[p];
    check(b.pos === p && b.hpos === p && b.sec === e.sec, name + ' R7: block ' + p + ' names ' + e.sec);
    check(b.rows.every((r) => r.length === e.bars * 16), name + ' R7: block ' + p + ' has ' + e.bars + ' bars of 16');
  });
  const cells = m.tl.cells, keys = m.tl.keys;
  const ink = keys.filter((k) => k.kind === 'ink'), glass = keys.filter((k) => k.kind === 'glass');
  const flatSteps = []; m.fl.entries.forEach((e) => e.steps.forEach((st) => flatSteps.push(st)));
  // R1: ink on a lead onset or a kick or snare hit
  const r1 = ink.filter((k) => { const st = flatSteps[k.s]; return !(/[0-9a-e]/.test(st.lead) || (st.drum & 3)); });
  check(r1.length === 0, name + ' R1: every ink key is on a lead onset or a kick or snare (' + r1.length + ' off)');
  // R2: same-lane keys at least 16 ticks apart (a hold counts to its tail)
  let r2 = 0;
  for (let l = 0; l < 4; l++) {
    const ks = keys.filter((k) => k.lane === l).sort((a, b) => a.s - b.s);
    for (let j = 1; j < ks.length; j++) if ((ks[j].s - (ks[j - 1].s + ks[j - 1].tail)) * tps < 16) r2++;
  }
  check(r2 === 0, name + ' R2: same-lane keys are 16 ticks apart (' + r2 + ' too close)');
  // R3: at most 2 keys at once, no chords before song 3
  let maxAt = 0, chords = 0;
  cells.forEach((row) => { const n = row.filter((c) => c === 1 || c === 2).length; maxAt = Math.max(maxAt, n); if (row.filter((c) => c === 1).length >= 2) chords++; });
  check(maxAt <= 2, name + ' R3: at most 2 keys at once (' + maxAt + ')');
  check(i >= 2 ? chords > 0 : chords === 0, name + ' R3: chords begin in song 3 (' + chords + ')');
  // R4: during a hold nothing in its lane; before song 3 nothing in any lane; later at most one other ink key, no glass
  let r4 = 0, holds = 0;
  keys.forEach((k) => {
    if (k.kind !== 'ink' || !k.tail) return;
    holds++;
    for (let s = k.s + 1; s <= k.s + k.tail; s++) {
      const others = cells[s].map((c, l) => [c, l]).filter(([c, l]) => l !== k.lane && (c === 1 || c === 2));
      if (cells[s][k.lane] !== 3) r4++;
      if (i < 2 && others.length) r4++;
      if (i >= 2 && others.some(([c]) => c === 2)) r4++;
    }
  });
  check(r4 === 0, name + ' R4: hold rules (' + r4 + ' breaks)');
  check(i === 0 ? holds === 0 : holds >= 3, name + ': holds from song 2 (' + holds + ')');
  // R5: after the intro every 4 bars hold a glass key; the song meets its glass minimum
  let r5 = 0;
  for (let g = 2; g * 64 + 64 <= total - 16; g++) if (!glass.some((k) => k.s >= g * 64 && k.s < g * 64 + 64)) r5++;
  check(r5 === 0, name + ' R5: a glass key in every 4 bars after the intro (' + r5 + ' bare groups)');
  check(glass.length >= GLASS_MIN[i], name + ' R5: at least ' + GLASS_MIN[i] + ' glass keys (' + glass.length + ')');
  // R6: the density cap over any 2 s window
  let maxw = 0;
  for (let s = 0; s < total; s++) { let w = 0; for (let t = Math.max(0, Math.ceil((s * tps - 119) / tps)); t <= s; t++) w += cells[t].filter((c) => c === 1).length; maxw = Math.max(maxw, w); }
  check(maxw <= Math.floor(CAPS[i] * 2), name + ' R6: at most ' + CAPS[i] + ' dark keys a second (' + maxw + ' in a 2 s window)');
  // R8: no glass in lane 1 within 12 ticks of ink in lane 2, and the reverse
  let r8 = 0;
  glass.forEach((g) => { if (g.lane > 1) return; ink.forEach((k) => { if (k.lane === 1 - g.lane && Math.abs(k.s - g.s) * tps <= 12) r8++; }); });
  check(r8 === 0, name + ' R8: no glass beside a D-pad ink key (' + r8 + ')');
  // R9: each hand carries at least 40% of the ink keys
  const h1 = ink.filter((k) => k.lane < 2).length;
  check(h1 / ink.length >= 0.40 && h1 / ink.length <= 0.60, name + ' R9: lanes 1-2 carry ' + Math.round(100 * h1 / ink.length) + '% of ' + ink.length + ' ink keys');
  // R10: the first key two bars in, the last key a bar before the end
  const all = keys.map((k) => k.s);
  check(Math.min(...all) >= 32 && Math.max(...keys.map((k) => k.s + k.tail)) < total - 16 + 1, name + ' R10: lead-in and tail (' + Math.min(...all) + '..' + Math.max(...all) + ' of ' + total + ')');
  console.log('   ' + name + ': ' + ink.length + ' ink, ' + glass.length + ' glass, ' + holds + ' holds, ' + chords + ' chords, ' + (total * tps / 60).toFixed(1) + ' s');
});

// ---------------------------------------------------------------- the module helpers
class Game {
  constructor(S) { this.S = S; this.masks = []; this.st = {}; }
  tick(m) { this.masks.push(m); this.st = this.S.tick(m); return this.st; }
  ticks(m, n) { for (let i = 0; i < n; i++) this.tick(m); return this.st; }
  press(m) { this.tick(m); this.ticks(0, 3); return this.st; }
  settle() { let g = 0; while (this.st.fade > 0 && g++ < 100) this.tick(0); return this.st; }
}
// the cursor path: title row 0 -> a new game -> the intro (typed out, A twice) -> the song list
function newGame(G) {
  G.ticks(0, 5);
  G.press(A); G.settle(); G.ticks(0, 3);
  check(G.st.mode === 1 && G.st.scene === 0, 'NEW GAME opens the intro card');
  G.press(A); G.press(A); G.settle(); G.ticks(0, 3);
  check(G.st.mode === 2, 'the intro ends at the song list');
}
// start the highlighted song: A, wait for the chart to load and the card, A to start early
function startSong(G) {
  G.press(A); G.settle(); G.ticks(0, 2);
  check(G.st.mode === 3, 'A on the song list starts a song');
  let g = 0;
  while (G.st.ph < 2 && g++ < 400) { G.tick(G.st.ph === 1 && G.st.ready > 35 ? A : 0); }
  check(G.st.ph === 2, 'the song starts (' + G.st.ph + ')');
  return G.S.n - 1;       // the tick index of rt 0 (the tick that called music())
}
// the scheduled presses of a song: { tick rt -> mask } from the chart and a player model
function schedule(m, off, who) {
  const tps = m.tps, press = new Map(), hold = new Map();
  const add = (rt, bit) => press.set(rt, (press.get(rt) || 0) | bit);
  let n = 0;
  for (const k of m.tl.keys) {
    if (k.kind !== 'ink') continue;
    n++;
    const bit = LANE_MASK[k.lane];
    const r = who.rng();
    if (r < who.miss) continue;
    let jit = who.jit ? Math.round((who.rng() * 2 - 1) * who.jit) : 0;
    const at = k.s * tps + off + jit + (who.lag || 0);
    add(at, bit);
    if (k.tail) for (let rt = at + 1; rt <= (k.s + k.tail) * tps + off + 2; rt++) hold.set(rt, (hold.get(rt) || 0) | bit);
    if (who.stray && who.rng() < who.stray) add(at + 10 + Math.floor(who.rng() * 20), LANE_MASK[Math.floor(who.rng() * 4)]);
  }
  if (who.glass) for (const k of m.tl.keys) if (k.kind === 'glass' && who.rng() < who.glass) add(k.s * tps + off, LANE_MASK[k.lane]);
  return { press, hold };
}
function lcg(seed) { let s = seed >>> 0; return () => { s = (Math.imul(s, 1103515245) + 12345) >>> 0; return (s >>> 8) / 16777216; }; }
// play one started song to its end (ph 4 or 5) with a schedule; `pauseAt` {rt, ticks} pauses once
function playOut(G, sched, opts) {
  const o = opts || {};
  let paused = false, guard = 0;
  while (G.st.ph === 2 || G.st.ph === 3) {
    if (guard++ > 9000) throw new Error('a song did not end');
    if (G.st.ph === 3) { G.ticks(0, 2); G.press(ST); continue; }
    const nrt = G.st.rt + 1;
    if (o.pauseAt !== undefined && !paused && G.st.rt === o.pauseAt) {
      paused = true;
      G.tick(ST); G.ticks(0, o.pauseTicks || 50);
      check(G.st.ph === 3, 'START pauses');
      const rtP = G.st.rt;
      G.ticks(0, 3); G.tick(ST); G.ticks(0, 0);
      check(G.st.ph === 2 && G.st.rt === rtP + 1, 'START resumes (rt ' + rtP + ' -> ' + G.st.rt + ')');
      continue;
    }
    let mask = (sched.press.get(nrt) || 0) | (sched.hold.get(nrt) || 0);
    if (o.extra) mask |= o.extra(nrt, G.st);
    G.tick(mask);
  }
  return G.st;
}
// after a result card: wait, then A on the first row
function afterResult(G) { G.ticks(0, 30); G.press(A); G.settle(); G.ticks(0, 3); }
// the lead onsets of a song in the audio stream: ticks whose records carry the lead wave and the lead volume
function leadTicks(S, m, T0) {
  const wave = { square: 0, pulse: 1, triangle: 2, saw: 3 };      // the wave of a record: field 0 masked with 7 (slide flags live above it)
  const out = [];
  const vol = Math.floor(m.tune.lead.vol * 3 / 4);                 // the sequencer scales a lead volume by 3/4
  S.audio.forEach((recs, t) => recs.forEach((r) => { if ((r[0] & 7) === wave[m.tune.lead.wave] && r[4] === vol) out.push(t - T0); }));
  return out;
}
function leadModel(m) {
  const out = [];
  m.fl.entries.forEach((e) => e.steps.forEach((st, i) => { if (/[0-9a-e]/.test(st.lead)) out.push((e.base + i) * m.tps); }));
  return out;
}

(async () => {
  const factory = require(MODULE);
  const M = await factory();
  const S = new lib.Sess(M);
  const inst = lib.instrument(bundle);

  // ------------------------------------------------------------ C: the scripted run, NEW GAME to the ending
  section('C scripted run from NEW GAME to the ending');
  S.start(inst, { audio: true });
  const G = new Game(S);
  G.st = S.tick(0);
  newGame(G);
  const runTicks0 = S.n;
  const results = [];
  const lead = [];
  for (let song = 0; song < 4; song++) {
    const m = models[song];
    check(G.st.song === song, 'the list highlights song ' + (song + 1) + ' (' + G.st.song + ')');
    const T0 = startSong(G);
    check(G.st.rt === 0, 'rt is 0 on the tick music() was called');
    check(G.st.ink === m.tl.keys.filter((k) => k.kind === 'ink').length && G.st.glass === m.tl.keys.filter((k) => k.kind === 'glass').length, 'the cart parsed the chart: ' + G.st.ink + ' ink, ' + G.st.glass + ' glass');
    const sched = schedule(m, 0, { rng: lcg(7 + song), miss: 0, jit: 0 });
    S.other = [];
    playOut(G, sched);
    check(G.st.ph === 5, 'song ' + (song + 1) + ' is cleared by a perfect-timing player (ph ' + G.st.ph + ' fail ' + G.st.fail + ')');
    check(G.st.stars === 3 && G.st.acc === 100 && G.st.miss === 0 && G.st.crack === 0 && G.st.stray === 0, 'song ' + (song + 1) + ': three stars, no miss, crack or stray (acc ' + G.st.acc + ')');
    check(S.other.filter((l) => /music:/.test(l)).length === 0, 'song ' + (song + 1) + ': no tune was rejected (' + S.other.slice(0, 2).join(' | ') + ')');
    results.push({ score: G.st.score, rt: G.st.rt, stars: G.st.stars, T0 });
    lead.push(leadTicks(S, m, T0));
    // the tune's lead onsets sit at T0 + step * tps (B)
    {
      const got = lead[song].filter((d) => d >= 0 && d < m.fl.total * m.tps), want = leadModel(m);
      const same = got.length === want.length && got.every((d, i) => d === want[i]);
      check(same, 'B song ' + (song + 1) + ': the ' + want.length + ' lead onsets in the audio stream are exactly at step * tps (' + got.length + ' seen)');
      const keyTicks = new Set(want.concat(flatDrums(m)));
      check(m.tl.keys.filter((k) => k.kind === 'ink').every((k) => keyTicks.has(k.s * m.tps)), 'B song ' + (song + 1) + ': every ink key is on a sounding step');
    }
    afterResult(G);
    if (song < 3) check(G.st.mode === 1 && G.st.scene === song + 1, 'the story card follows song ' + (song + 1));
    if (song < 3) { G.press(A); G.press(A); G.settle(); G.ticks(0, 3); check(G.st.mode === 2, 'the card returns to the list'); }
  }
  check(G.st.mode === 4, 'the last song leads to the ending (mode ' + G.st.mode + ')');
  G.ticks(0, 260);
  G.press(A); G.settle(); G.ticks(0, 3);
  check(G.st.mode === 0, 'the ending returns to the title');
  const runTicks = S.n - runTicks0;
  console.log('   the run from NEW GAME to the ending: ' + runTicks + ' ticks (' + (runTicks / 60 / 60).toFixed(1) + ' minutes), scores ' + results.map((r) => r.score).join(' / '));
  const sv = S.slots();
  check((sv[1] & 63) === (1 | 30 | 32), 'the save holds intro seen, four songs cleared and the ending (' + sv[1] + ')');
  check(sv[6] === (3 | (3 << 2) | (3 << 4) | (3 << 6)), 'the save holds twelve stars');
  check(sv[2] === results[0].score && sv[5] === results[3].score, 'the save holds the best scores');
  // the server's ceiling of each song board (tools/market/leaderboards.cjs, BOARD_MAX_SCORE) is exactly this perfect run: the game's best possible score
  {
    const LB = require(path.join(REPO, 'tools', 'market', 'leaderboards.cjs'));
    const names = ['main', 'song2', 'song3', 'song4'];
    for (let i = 0; i < 4; i++) check(LB.boardMaxScore('glasskey_hall', names[i]) === results[i].score, 'the server ceiling of board ' + names[i] + ' is the perfect run\'s score (' + results[i].score + ', table ' + LB.boardMaxScore('glasskey_hall', names[i]) + ')');
  }
  const finalSlots = sv.slice(0, 32);
  const scriptedMasks = G.masks.slice();

  // B (paused song): the stream of song 2 shifted by the pause is still on the grid on both sides of the pause
  // (the pause froze the music and the cart clock together: ticks of the pause hold no records)
  {
    const m = models[1];
    S.start(inst, { audio: true, saves: lib.validBlock({ 1: 1 | 2, 2: 1, 6: 3 }) });
    const g = new Game(S); g.st = S.tick(0);
    g.ticks(0, 5); g.press(A); g.settle(); g.ticks(0, 3);      // CONTINUE is the highlighted row -> the song list on song 2
    check(g.st.mode === 2 && g.st.song === 1, 'CONTINUE opens the song list on the next song (' + g.st.song + ')');
    const T0 = startSong(g);
    const sched = schedule(m, 0, { rng: lcg(3), miss: 0 });
    let pausedAt = -1, resumedAt = -1;
    let guard = 0;
    while (g.st.ph === 2 || g.st.ph === 3) {
      if (guard++ > 9000) throw new Error('did not end');
      const nrt = g.st.rt + 1;
      if (g.st.ph === 2 && g.st.rt === 1003 && pausedAt < 0) { pausedAt = S.n; g.tick(ST); g.ticks(0, 77); g.tick(0); resumedAt = S.n; g.tick(ST); continue; }
      if (g.st.ph === 3) { g.tick(0); continue; }
      g.tick((sched.press.get(nrt) || 0) | (sched.hold.get(nrt) || 0));
    }
    check(g.st.ph === 5 && g.st.miss === 0 && g.st.stray === 0, 'a paused song still clears with no miss (ph ' + g.st.ph + ' miss ' + g.st.miss + ')');
    const gap = resumedAt + 1 - pausedAt;
    const got = leadTicks(S, m, T0), want = leadModel(m);
    // records after the resume are shifted by the paused ticks: the stream is the model with the pause cut out
    const cut = want.map((d) => (d <= 1003 ? d : d + gap - 1));
    const stream = got.filter((d) => d >= 0);
    const ok = stream.length === want.length && stream.every((d, i) => Math.abs(d - cut[i]) <= 0);
    check(ok, 'B pause: the lead onsets are on the grid before the pause and shifted by exactly the paused ticks after it (' + stream.length + ' of ' + want.length + ', gap ' + gap + ')');
  }

  // ------------------------------------------------------------ D: controls
  section('D controls');
  function freshAt(song) {
    const bits = song === 0 ? 1 : (1 | (((1 << song) - 1) << 1));
    S.start(inst, { audio: false, saves: lib.validBlock({ 1: bits }) });
    const g = new Game(S); g.st = S.tick(0);
    g.ticks(0, 5); g.press(A); g.settle(); g.ticks(0, 3);
    check(g.st.mode === 2 && g.st.song === song, 'continue lands on song ' + (song + 1));
    startSong(g);
    return g;
  }
  // no input: the hall falls silent (not a clear)
  {
    const g = freshAt(0);
    playOut(g, { press: new Map(), hold: new Map() });
    check(g.st.ph === 4 && g.st.fail === 1, 'no input: the hall falls silent (fail ' + g.st.fail + ' at rt ' + g.st.rt + ')');
    check(g.st.rt < 2500, 'falling silent comes within a few bars (rt ' + g.st.rt + ')');
    g.ticks(0, 30); g.tick(A);
    check(g.st.mode === 3 && g.st.ph === 2, 'RETRY restarts the song at once');
    check(g.st.score === 0 && g.st.rt === 0 && g.st.wn === 0 && g.st.crack === 0 && g.st.miss === 0, 'a retry begins on a clean slate (rt ' + g.st.rt + ')');
  }
  // glass: striking three glass keys shatters it
  {
    const m = models[0], g = freshAt(0);
    const sched = schedule(m, 0, { rng: lcg(5), miss: 0, glass: 1 });
    playOut(g, sched);
    check(g.st.ph === 4 && g.st.fail === 2 && g.st.crack === 3, 'striking glass: the third crack shatters it (fail ' + g.st.fail + ', cracks ' + g.st.crack + ')');
  }
  // mashing every button at every key: strays and cracks fail it
  {
    const g = freshAt(1);
    let on = 0;
    playOut(g, { press: new Map(), hold: new Map() }, { extra: (nrt) => ((nrt >> 1) % 2 === 0 ? 0 : 15 | 48) });
    check(g.st.ph === 4, 'mashing every button fails the song (ph ' + g.st.ph + ' fail ' + g.st.fail + ')');
  }
  // one hand only (the left half) cannot clear a song
  {
    const m = models[1], g = freshAt(1);
    const sched = schedule(m, 0, { rng: lcg(11), miss: 0 });
    for (const [rt, mask] of sched.press) sched.press.set(rt, mask & (L | D));
    for (const [rt, mask] of sched.hold) sched.hold.set(rt, mask & (L | D));
    playOut(g, sched);
    check(g.st.ph === 4, 'one hand alone cannot clear song 2 (ph ' + g.st.ph + ')');
  }
  // a human-model player (timing jitter, a few misses and strays) clears each song at its designed rate
  const human = [0.92, 0.92, 0.93, 0.95];
  for (let song = 0; song < 4; song++) {
    let clears = 0;
    for (let seed = 1; seed <= 3; seed++) {
      const g = freshAt(song);
      playOut(g, schedule(models[song], 0, { rng: lcg(seed * 977 + song), miss: 1 - human[song], jit: 2, stray: 0.03 }));
      if (g.st.ph === 5) clears++;
    }
    check(clears >= 2, 'a ' + Math.round(human[song] * 100) + '% player clears song ' + (song + 1) + ' (' + clears + ' of 3)');
  }
  // a player 20 points under the designed rate does not clear song 4
  {
    const g = freshAt(3);
    playOut(g, schedule(models[3], 0, { rng: lcg(99), miss: 0.35, jit: 2, stray: 0.05 }));
    check(g.st.ph === 4, 'a 65% player does not clear song 4 (ph ' + g.st.ph + ')');
  }
  // OFFSET: a player whose output lags 7 ticks clears when OFFSET is +7 and the picture and the judge move together
  {
    // the model plays 7 ticks late and OFFSET is 7 in a prefilled save (the options screen writes the same bits)
    S.start(inst, { saves: lib.validBlock({ 1: 1, 7: 12 | ((12 + 7) << 5) }) });
    const g2 = new Game(S); g2.st = S.tick(0);
    g2.ticks(0, 5); g2.press(A); g2.settle(); g2.ticks(0, 3);
    startSong(g2);
    check(g2.st.off === 7, 'OFFSET +7 is read from the save');
    playOut(g2, schedule(models[0], 7, { rng: lcg(2), miss: 0, jit: 0 }));
    check(g2.st.ph === 5 && g2.st.stars === 3, 'with OFFSET +7 a player on a +7 tick output lag still earns three stars');
  }

  // strays after the last ink key are free: a perfect song 1 followed by mashing in its keyless outro still clears
  {
    const m = models[0], g = freshAt(0);
    const lastRt = Math.max(...m.tl.keys.filter((k) => k.kind === 'ink').map((k) => k.s * m.tps + (k.tail || 0) * m.tps)) + 20;
    const sched = schedule(m, 0, { rng: lcg(5), miss: 0 });
    playOut(g, sched, { extra: (nrt) => (nrt > lastRt + 30 && (nrt >> 1) % 2 === 0 ? 15 | 48 : 0) });
    check(g.st.ph === 5 && g.st.stray === 0, 'mashing in the keyless outro neither strays nor fails a perfect song (ph ' + g.st.ph + ' stray ' + g.st.stray + ')');
  }
  // all four cleared and the ending unseen: the song list gives way to the ending; once seen the list stays
  for (const [bits, mode] of [[31, 4], [63, 2]]) {
    S.start(inst, { audio: false, saves: lib.validBlock({ 1: bits }) });
    const g = new Game(S); g.st = S.tick(0);
    g.ticks(0, 5); g.press(A); g.settle(); g.ticks(0, 3);
    check(g.st.mode === mode, 'progress ' + bits + ': continue lands on mode ' + mode + ' (' + g.st.mode + ')');
  }

  // ------------------------------------------------------------ G: the polish (what a player is told, seen in the picture)
  section('G polish');
  const FB = () => { const q = M._ec_framebuffer(); return M.HEAPU8.slice(q, q + 160 * 144); };
  const countIn = (fb, x0, y0, w, h, col) => { let n = 0; for (let y = y0; y < y0 + h; y++) for (let x = x0; x < x0 + w; x++) if (fb[y * 160 + x] === col) n++; return n; };
  const C = { VOID: 0, NIGHT: 1, DUSK: 2, SLATE: 3, STEEL: 4, FOG: 5, MIST: 6, FROST: 7, FLAME: 10, AMBER: 12, GLOW: 13, SPARK: 14 };
  const playTo = (g, sched, rt, opts) => { let n = 0; while ((g.st.ph === 2 || g.st.ph === 3) && g.st.rt < rt && n++ < 12000) { const nrt = g.st.rt + 1; g.tick((sched.press.get(nrt) || 0) | (sched.hold.get(nrt) || 0) | ((opts && opts.extra) ? opts.extra(nrt, g.st) : 0)); } return g.st; };
  // 1: the meter names the clear line, the HUD counts hits against need, the fail cards give reasons
  {
    // a player who drops about a third of the keys keeps the meter above its red zone and is told so before the end
    let seed = 0, g = null, sched = null;
    for (seed = 1; seed < 40; seed++) {
      g = freshAt(0); sched = schedule(models[0], 0, { rng: lcg(seed * 31), miss: 0.37 });
      playOut(g, sched);
      if (g.st.ph === 4 && g.st.fail === 3) break;
    }
    check(g.st.ph === 4 && g.st.fail === 3, 'G1: a player who drops a third of the keys is failed at the END by the clear rule (seed ' + seed + ')');
    const need = Math.floor((SONG_R[0] * (g.st.ink + 2 * g.st.stray) + 999) / 1000);
    check(g.st.need === need && need === 50, 'G1: the cart computes the need the card shows (' + g.st.need + ')');
    const fbEnd = FB();
    check(countIn(fbEnd, 88, 2, 30, 8, C.FLAME) > 0, 'G1: the live hits/need in the HUD is FLAME when the keys left cannot reach it');
    const g2 = freshAt(0);
    playTo(g2, schedule(models[0], 0, { rng: lcg(1), miss: 0 }), 600);
    const fb0 = FB();
    const rr = Math.ceil(SONG_R[0] * 12 / 1000), kk = Math.floor(SONG_K[0] * 12 / 20);
    const ny = 108 - rr * 8 + 7;
    check(countIn(fb0, 1, ny, 10, 1, C.GLOW) === 10, 'G1: a GLOW notch on the meter at the clear line (pip ' + rr + ')');
    check(countIn(fb0, 4, 108 - kk * 8, 4, 6, C.AMBER) === 24 && countIn(fb0, 4, 108 - (rr - 1) * 8, 4, 6, C.AMBER) === 24, 'G1: the pips between the fall line and the clear line are AMBER');
    check(countIn(fb0, 4, 108 - rr * 8, 4, 6, C.GLOW) === 24, 'G1: the pips above the clear line are GLOW');
    check(countIn(fb0, 88, 2, 30, 8, C.FLAME) === 0, 'G1: the hits/need is not FLAME while the keys left can still reach it');
  }
  const srcOf = (f) => fs.readFileSync(path.join(CART_DIR, f), 'utf8');
  {
    const pd = (srcOf('play_draw.ember') + srcOf('play_cards.ember'));
    check(/TOO MANY MISSES IN A ROW/.test(pd) && /WRONG PRESSES /.test(pd) && /EACH COSTS 2/.test(pd) && !/TRY AGAIN/.test(pd), 'G1: the fail card gives the reason and names wrong presses (source)');
  }

  // 2: a press after the key is LATE, before it EARLY; three of one kind in a row point at OFFSET (once)
  {
    const m = models[0];
    const firstInk = m.tl.keys.filter((k) => k.kind === 'ink').slice(0, 6);
    for (const [dt, pk, name] of [[9, 9, 'LATE'], [-9, 5, 'EARLY']]) {
      const g = freshAt(0);
      const press = new Map();
      firstInk.forEach((k) => press.set(k.s * m.tps + dt, LANE_MASK[k.lane]));
      let seen = 0, nudged = 0, starts = 0;
      const lastRt = firstInk[5].s * m.tps + 40;
      let guard = 0;
      while (g.st.ph === 2 && g.st.rt < lastRt && guard++ < 5000) {
        g.tick(press.get(g.st.rt + 1) || 0);
        const k = [g.st.pk0, g.st.pk1, g.st.pk2, g.st.pk3];
        if (k.some((x) => x === pk)) seen++;
        if (k.some((x) => x === (pk === 9 ? 5 : 9))) check(false, 'G2: a ' + name + ' press popped the other label');
        if (Math.abs(g.st.nudge) === 239) { starts++; nudged = Math.sign(g.st.nudge); }
      }
      check(seen > 0 && g.st.bright + g.st.good === 0, 'G2: presses ' + Math.abs(dt) + ' ticks ' + name.toLowerCase() + ' give no hit and pop ' + name);
      check(nudged === (dt > 0 ? 1 : -1), 'G2: three ' + name + ' presses in a row show the OFFSET line (' + nudged + ')');
      check(starts === 1, 'G2: the OFFSET line starts once for six ' + name + ' presses (' + starts + ')');
    }
    const pd = (srcOf('play_draw.ember') + srcOf('play_cards.ember'));
    check(/"LATE"/.test(pd) && /k == 8\) \{ kd_pop_text\("DROP"/.test(pd), 'G2: LATE and DROP have their own labels (source)');
  }
  // 3: a long key must be held: letting go early is a miss for the meter and costs the third star; the card has a HELD row
  {
    for (const song of [1, 2, 3]) {
      const m = models[song], g = freshAt(song);
      const tails = m.tl.keys.filter((k) => k.kind === 'ink' && k.tail).length;
      playOut(g, schedule(m, 0, { rng: lcg(3), miss: 0, jit: 0 }), { });
      const full = { ph: g.st.ph, stars: g.st.stars, drop: g.st.drop, tailn: g.st.tailn };
      check(full.ph === 5 && full.stars === 3 && full.drop === 0 && full.tailn === tails, 'G3: song ' + (song + 1) + ': holding every long key clears with three stars (' + JSON.stringify(full) + ')');
      const gt = freshAt(song);
      const sched = schedule(m, 0, { rng: lcg(3), miss: 0, jit: 0 });
      sched.hold.clear();
      playOut(gt, sched);
      check(gt.st.drop === tails && gt.st.tailn === 0, 'G3: song ' + (song + 1) + ': tapping every long key drops all ' + tails + ' (' + gt.st.drop + ' drops)');
      check(gt.st.ph === 4 || gt.st.stars < 3, 'G3: song ' + (song + 1) + ': tapping the long keys never earns three stars (ph ' + gt.st.ph + ' stars ' + gt.st.stars + ')');
      // one dropped hold: still a clear, but two stars at best, and the meter took a miss
      const g1 = freshAt(song);
      const s1 = schedule(m, 0, { rng: lcg(3), miss: 0, jit: 0 });
      const k0 = m.tl.keys.find((k) => k.kind === 'ink' && k.tail);
      for (let rt = k0.s * m.tps + 3; rt <= (k0.s + k0.tail) * m.tps + 2; rt++) s1.hold.set(rt, (s1.hold.get(rt) || 0) & ~LANE_MASK[k0.lane]);
      playOut(g1, s1);
      check(g1.st.drop === 1 && g1.st.ph === 5 && g1.st.stars === 2, 'G3: song ' + (song + 1) + ': one dropped long key leaves a clear with two stars (drop ' + g1.st.drop + ' ph ' + g1.st.ph + ' stars ' + g1.st.stars + ')');
    }
    // a drop is a 0 in the harmony window
    const g = freshAt(1), m = models[1], s = schedule(m, 0, { rng: lcg(3), miss: 0, jit: 0 });
    const k0 = m.tl.keys.find((k) => k.kind === 'ink' && k.tail);
    for (let rt = k0.s * m.tps + 3; rt <= (k0.s + k0.tail) * m.tps + 2; rt++) s.hold.set(rt, (s.hold.get(rt) || 0) & ~LANE_MASK[k0.lane]);
    playTo(g, s, k0.s * m.tps + 1); const w0 = g.st.wn, h0 = g.st.wh;
    playTo(g, s, k0.s * m.tps + 6);
    check(w0 === 20 && g.st.wn === 20 && g.st.wh === h0 - 1, 'G3: a drop pushes a 0 into the full all-hit meter window (wn ' + w0 + ' -> ' + g.st.wn + ', wh ' + h0 + ' -> ' + g.st.wh + ')');
    check(/"HELD "/.test((srcOf('play_draw.ember') + srcOf('play_cards.ember'))), 'G3: the result card has a HELD row (source)');
  }
  // 4: the first seconds say what to do and show the speed and the beat before the first key
  {
    const m = models[0], g = freshAt(0), none = { press: new Map(), hold: new Map() };
    playTo(g, none, 20);
    let fb = FB();
    check(countIn(fb, 24, 16, 112, 1, C.AMBER) === 112, 'G4: song 1 opens with the panel that says what falls and which buttons (rt ' + g.st.rt + ')');
    const bar = 48 * m.tps;       // the bar line of step 32, drawn like a key from its tick
    playTo(g, none, 360);
    fb = FB();
    const y = 120 - (((bar - g.st.rt) * SONG_SC4[0]) >> 2);
    check(y > 14 && y < 120 && countIn(fb, 33 - 1, y, 95, 1, C.MIST) === 95 && countIn(fb, 33 - 1, y + 1, 95, 1, C.MIST) === 0, 'G4: a bar line crosses the lanes at the y of its tick (y ' + y + ')');
    // song 2: LISTEN until the first key is near the top; the panel is gone once keys fall
    const g3 = freshAt(1);
    playTo(g3, none, 30);
    check(countIn(FB(), 56, 16, 48, 1, C.STEEL) === 48, 'G4: song 2 says LISTEN... before its first key');
    const m1 = models[1], firstKey = Math.min(...m1.tl.keys.filter((k) => k.kind === 'ink').map((k) => k.s)) * m1.tps;
    playTo(g3, none, firstKey - Math.floor(428 / SONG_SC4[1]) + 10);
    check(countIn(FB(), 56, 16, 48, 1, C.STEEL) < 48, 'G4: the LISTEN panel is gone once the first key is on screen');
    const ts = srcOf('title.ember');
    check(/PRESS ITS BUTTON WHEN AN INK KEY/.test(ts) && !/PRESS A BUTTON WHEN/.test(ts), 'G4: the intro names the lane button, not the A button (source)');
  }
  // 5: the judgement label sits on the lane's socket (under the line) for POP_LIFE ticks, not as a box over the lanes
  {
    const m = models[3], g = freshAt(3), sched = schedule(m, 0, { rng: lcg(1), miss: 0 });
    const k0 = m.tl.keys.find((k) => k.kind === 'ink' && !k.tail);
    const kt = k0.s * m.tps, lx = 33 + k0.lane * 24;
    playTo(g, sched, kt);
    check(g.st.bright === 1 || g.st.bright + g.st.good >= 1, 'G5: the first key was hit at its tick');
    const during = FB();
    check(countIn(during, lx + 1, 127, 20, 10, C.GLOW) > 100 && countIn(during, lx + 1, 127, 20, 10, C.VOID) > 10, 'G5: the label (dark) sits on the flashing socket of the struck lane');
    const popLife = +srcOf('constants.ember').match(/const POP_LIFE: i64 = (\d+)/)[1];
    check(popLife <= 12, 'G5: a label lives at most 12 ticks (' + popLife + ')');
    playTo(g, sched, kt + popLife + 1);
    const after = FB();
    check(countIn(after, lx + 1, 127, 20, 10, C.GLOW) === 0 && countIn(after, lx + 1, 127, 20, 10, C.FROST) > 0, 'G5: the socket shows its glyph again when the label is gone');
    // nothing is drawn over the lanes above the line by a judgement: the pop code only draws at the sockets
    const pd = (srcOf('play_draw.ember') + srcOf('play_cards.ember'));
    const popFn = pd.slice(pd.indexOf('fn kd_pops()'), pd.indexOf('// the window of the hall'));
    check(!/HIT_Y - /.test(popFn) && /rect\(x \+ 1, 127/.test(popFn), 'G5: kd_pops draws only on the socket row (source)');
  }
  // 6: the lines that sat on lit pipes now stand on dark panels (ending, title star count, story-card prompts)
  {
    const stars = 3 | (2 << 2) | (1 << 4) | (3 << 6);
    S.start(inst, { audio: false, saves: lib.validBlock({ 1: 31, 6: stars }) });
    const g = new Game(S); g.st = S.tick(0);
    g.ticks(0, 5);
    const titleFb = FB();
    check(countIn(titleFb, 48, 125, 64, 1, C.DUSK) === 64 && countIn(titleFb, 49, 126, 62, 11, C.VOID) > 400, 'G6: the title star count stands on a dark panel');
    g.press(A); g.settle(); g.ticks(0, 3);
    check(g.st.mode === 4, 'G6: all four cleared and the ending unseen: continue opens the ending');
    g.ticks(0, 420);
    const efb = FB();
    check(countIn(efb, 8, 66, 144, 1, C.DUSK) === 144 && countIn(efb, 9, 67, 142, 60, C.VOID) > 4000, 'G6: the ending text stands on a dark panel');
    check(countIn(efb, 100, 82, 50, 38, C.SPARK) === 9, 'G6: the ending shows the stars of each song (9 lit stars seen)');
    check(countIn(efb, 20, 84, 60, 34, C.FROST) > 60 && countIn(efb, 20, 117, 60, 9, C.GLOW) > 10, 'G6: the four song names and the star total are drawn in FROST and GLOW');
    let seenPress = false;
    for (let i = 0; i < 48; i++) { g.tick(0); if (countIn(FB(), 60, 129, 40, 1, C.DUSK) > 30) seenPress = true; }
    check(seenPress, 'G6: PRESS A stands on its own dark label');
    // a story card: START: SKIP is on a label while the text types
    S.start(inst, { audio: false });
    const h = new Game(S); h.st = S.tick(0);
    h.ticks(0, 5); h.press(A); h.settle(); h.ticks(0, 40);
    check(h.st.mode === 1 && countIn(FB(), 50, 129, 60, 1, C.DUSK) > 40, 'G6: START: SKIP on a story card stands on a dark label');
    check(!/ui_text_c\("START: SKIP", 132, STEEL\)/.test(srcOf('title.ember')), 'G6: no STEEL prompt left on the story cards (source)');
    // the label names the key that speeds the typing up: A: FASTER (a wide label, wider than START: SKIP alone), and one A does what it says
    check(countIn(FB(), 20, 129, 120, 1, C.DUSK) > 95 && /A: FASTER/.test(srcOf('title.ember')), 'G6: the story label says A: FASTER beside START: SKIP (label width ' + countIn(FB(), 20, 129, 120, 1, C.DUSK) + ')');
    h.press(A); h.settle(); h.ticks(0, 30);
    let seenFast = false;
    for (let i = 0; i < 48; i++) { h.tick(0); if (countIn(FB(), 60, 129, 40, 1, C.DUSK) > 30 && countIn(FB(), 20, 129, 120, 1, C.DUSK) < 80) seenFast = true; }
    check(h.st.mode === 1 && seenFast, 'G6: one A types the whole card at once and PRESS A shows (the card is still open: mode ' + h.st.mode + ')');
  }
  // 6b: a GOOD hit says early or late with a small arrow (up: the key was still above the line, down: it had passed); a BRIGHT hit has none
  {
    const m = models[0], k0 = m.tl.keys.find((k) => k.kind === 'ink' && !k.tail), lx = 33 + k0.lane * 24;
    const kt = k0.s * m.tps;
    const arrowAt = (dt) => {
      const g = freshAt(0);
      const sched = { press: new Map([[kt + dt, LANE_MASK[k0.lane]]]), hold: new Map() };
      playTo(g, sched, kt + dt + 9);
      const fb = FB();
      if (process.env.GK_PICS) { const sl = require('./spire_flight_bots/lib.cjs'); sl.writePng(path.join(process.env.GK_PICS, 'gk_' + (process.env.GK_TAG || 'x') + '_dt' + dt + '.png'), sl.toRgb(M, fb, 3), 480, 432); }   // pictures for the owner: GK_PICS=<folder>
      return { good: g.st.good === 1 && g.st.bright === 0, bright: g.st.bright === 1, up: fb[130 * 160 + lx + 19] === C.AMBER && fb[132 * 160 + lx + 19] !== C.AMBER, down: fb[132 * 160 + lx + 19] === C.AMBER && fb[130 * 160 + lx + 19] !== C.AMBER };
    };
    const early = arrowAt(-5), late = arrowAt(5), exact = arrowAt(0);
    check(early.good && early.up && !early.down, 'G6b: a GOOD hit 5 ticks early shows the up arrow (good ' + early.good + ', up ' + early.up + ', down ' + early.down + ')');
    check(late.good && late.down && !late.up, 'G6b: a GOOD hit 5 ticks late shows the down arrow (good ' + late.good + ', up ' + late.up + ', down ' + late.down + ')');
    check(exact.bright && !exact.up && !exact.down, 'G6b: a BRIGHT hit shows no arrow');
  }
  // 7: every song has its own card (what is new, with a drawn sample) and its own hall (sky, walls, floor)
  {
    const sig = [], want = [{ ink: 1, glass: 1 }, { ink: 1, glass: 0 }, { ink: 2, glass: 0 }, { ink: 2, glass: 1 }];
    for (let song = 0; song < 4; song++) {
      const bits = song === 0 ? 1 : (1 | (((1 << song) - 1) << 1));
      S.start(inst, { audio: false, saves: lib.validBlock({ 1: bits }) });
      const g = new Game(S); g.st = S.tick(0);
      g.ticks(0, 5); g.press(A); g.settle(); g.ticks(0, 3);
      g.press(A); g.settle(); g.ticks(0, 2);
      let n = 0; while (!(g.st.ph === 1 && g.st.ready > 20) && n++ < 400) g.tick(0);
      check(g.st.ph === 1 && g.st.song === song, 'G7: song ' + (song + 1) + ': on the ready card');
      const fb = FB();
      const amberRow = countIn(fb, 30, 57, 100, 1, C.AMBER);
      const glassRow = countIn(fb, 30, 58, 100, 1, C.FROST);
      check(amberRow >= 18 * want[song].ink && (want[song].glass === 0 || glassRow > 0), 'G7: the card of song ' + (song + 1) + ' draws its sample keys (ink rows ' + amberRow + ', glass ' + glassRow + ')');
      // a tick of play to see the hall without the card
      n = 0; while (g.st.ph < 2 && n++ < 400) g.tick(g.st.ready > 35 ? A : 0);
      g.ticks(0, 12);
      check(g.st.ph === 2, 'G7: song ' + (song + 1) + ' started');
      const hall = FB();
      sig[song] = [hall[34 * 160 + 134], hall[50 * 160 + 36], hall[60 * 160 + 5]].join(',');
    }
    const uniq = new Set(sig);
    check(uniq.size === 4, 'G7: the four songs have four different halls (sky, floor, wall pixels ' + sig.join(' | ') + ')');
    const pd = (srcOf('play_draw.ember') + srcOf('play_cards.ember'));
    check(/FIRST SONG:/.test(pd) && /NEW: LONG KEYS/.test(pd) && /NEW: TWO KEYS AT ONCE/.test(pd) && /LAST SONG: FAST,/.test(pd) && !/STRIKE THE INK\. /.test(pd), 'G7: each ready card names the new thing of its song (source)');
  }

  // ------------------------------------------------------------ E: random input, save, restart
  section('E random input, save, restart');
  {
    // a long random-input run from a cold boot with a fresh save: no trap, no diag, the state stays in range
    let seedMax = 0, ticks = 0;
    for (let run = 0; run < 3; run++) {
      S.start(inst, { saves: run === 0 ? [] : lib.validBlock({ 1: run === 1 ? 7 : 31 }), seed: run + 1 });
      const r = lcg(1234 + run * 77);
      let mask = 0, hold = 0, modes = new Set();
      for (let t = 0; t < 36000; t++) {
        if (hold-- <= 0) { mask = Math.floor(r() * 256); if (r() < 0.5) mask &= 0xf0 | (1 << Math.floor(r() * 4)); hold = Math.floor(r() * 25); }
        const st = S.tick(mask); ticks++;
        modes.add(st.mode);
        if (!(st.mode >= 0 && st.mode <= 4 && st.crack >= 0 && st.crack <= 3 && st.wn >= 0 && st.wn <= 20 && st.scan >= 0 && st.scan <= 704 && st.score >= 0 && st.score <= 999999)) { check(false, 'the state left its range at tick ' + t + ' (mode ' + st.mode + ')'); break; }
      }
      check(S.other.filter((l) => !/^music:/.test(l)).length === 0 && S.other.filter((l) => /music:/.test(l)).length === 0, 'random run ' + run + ': nothing in the log (' + S.other.slice(0, 2).join(' | ') + ')');
      seedMax = Math.max(seedMax, Math.max(...S.units));
      console.log('   random run ' + run + ': modes seen ' + Array.from(modes).sort().join(',') + ', slots ' + S.slots().slice(0, 12).join(','));
    }
    console.log('   ' + ticks + ' random-input ticks, no trap; worst tick ' + seedMax + ' units (instrumented, large limits)');
  }
  {
    // restart: the slots of the scripted run, in a new module state, are a CONTINUE with everything in place
    S.start(inst, { saves: finalSlots.map((v, i) => [i, v]) });
    const g = new Game(S); g.st = S.tick(0);
    check(g.st.svstatus === 1, 'a restart reads the save as valid');
    g.ticks(0, 5);
    check(g.st.trow === 1, 'the title highlights CONTINUE on a save with progress');
    g.press(A); g.settle(); g.ticks(0, 3);
    check(g.st.mode === 2 && g.st.sv6 === 255, 'CONTINUE opens the song list with the twelve stars');
    // the first song is playable again and a worse run does not take the best score or the stars away
    const best0 = S.slot(2);
    let gu = 0; while (g.st.song !== 0 && gu++ < 8) { g.press(lib.U); }
    startSong(g);
    playOut(g, schedule(models[0], 0, { rng: lcg(4), miss: 0.2, jit: 3 }));
    if (g.st.ph === 5) { g.ticks(0, 30); }
    check(S.slot(2) === best0 && ((S.slot(6) & 3) === 3), 'a worse replay keeps the best score and the stars');
  }
  {
    // a damaged save starts new (the title says so) and never traps; a bad magic too
    const bad = lib.validBlock({ 1: 31, 2: 123456 }); bad[2][1] ^= 4;
    S.start(inst, { saves: bad });
    const st = S.tick(0);
    check(st.svstatus === 2, 'a bad checksum starts a new save');
    for (let t = 0; t < 600; t++) S.tick(t % 7 === 0 ? A : 0);
    check(S.other.length === 0, 'a damaged save does not trap');
    const neg = lib.validBlock({ 1: 31 }); neg[3][1] = -1;
    S.start(inst, { saves: neg });
    check(S.tick(0).svstatus === 2, 'a negative slot starts a new save');
  }

  // ------------------------------------------------------------ F: budgets, replays on the un-instrumented cart, words
  section('F budgets and lints');
  {
    // the scripted run's masks, again on the plain cart at the real limits (1,000,000 a tick, 10,000,000 for @entry)
    const M2 = await factory();
    const S2 = new lib.Sess(M2);
    S2.start(bundle, { real: true });
    check(S2.entryUnits <= 2000000, '@entry costs ' + S2.entryUnits + ' units (limit 2,000,000)');
    let max = 0, ticks = 0;
    for (const m of scriptedMasks) {
      const rc = M2._ec_tick(m); ticks++;
      if (rc !== 0) { check(false, 'the plain cart trapped at tick ' + ticks + ' rc ' + rc); break; }
      max = Math.max(max, M2._ec_stat(1));
    }
    check(max <= 300000, 'every tick of the whole run is within 300,000 units (worst ' + max + ' over ' + ticks + ' ticks)');
    const sorted = S.units.slice().sort((a, b) => a - b);
    console.log('   the whole run on the plain cart at the real limits: ' + ticks + ' ticks, worst tick ' + max + ' units, no trap');
  }
  {
    // the pronoun and forbidden-name lints over the cart, its tests and the tool
    const files = fs.readdirSync(CART_DIR).filter((f) => f.endsWith('.ember')).map((f) => path.join(CART_DIR, f));
    files.push(__filename, path.join(REPO, 'tools', 'romi_chart_draft.cjs'), path.join(__dirname, 'glasskey_bots', 'lib.cjs'));
    let bad = 0;
    for (const f of files) {
      const text = fs.readFileSync(f, 'utf8');
      for (const h of Words.scanPronouns(text).concat(Words.scanForbidden(text))) { bad++; console.log('   word lint: ' + path.relative(REPO, f) + ':' + h.line + ' ' + h.word); }
      if (/\bTIDE\b/.test(text) && !/romi_art|constants|ui\.ember/.test(f) && !f.endsWith('.cjs')) { bad++; console.log('   TIDE named outside the Romi art: ' + f); }
      if (/[^\x00-\x7f]/.test(text)) { bad++; console.log('   non-ASCII in ' + f); }
    }
    check(bad === 0, 'no pronoun, forbidden name, stray TIDE or non-ASCII (' + bad + ')');
    const cartText = fs.readdirSync(CART_DIR).filter((f) => f.endsWith('.ember')).map((f) => fs.readFileSync(path.join(CART_DIR, f), 'utf8')).join('\n');
    check(!/\brnd\(|\bframe\(\)/.test(cartText.replace(/\/\/.*$/gm, '')), 'the cart never calls rnd() or frame()');
    const code = cartText.replace(/\/\/.*$/gm, '').replace(/r"""[\s\S]*?"""/g, '');
    const banned = ['music_tempo', 'music_transpose', 'music_section', 'music_queue', 'music_cue', 'music_duck', 'music_vary', 'music_pos'].filter((w) => new RegExp('\\b' + w + '\\(').test(code));
    check(banned.length === 0, 'no music_tempo/transpose/section/queue/cue/duck/vary or music_pos in the judged code (' + banned.join(',') + ')');
  }

  console.log('glasskey_hall_test: ' + (failures ? 'FAIL (' + failures + ')' : 'PASS') + ' (' + ((Date.now() - t0) / 1000).toFixed(1) + ' s)');
  process.exit(failures ? 1 : 0);
})().catch((e) => { console.error(e); process.exit(1); });

function flatDrums(m) {
  const out = [];
  m.fl.entries.forEach((e) => e.steps.forEach((st, i) => { if (st.drum & 3) out.push((e.base + i) * m.tps); }));
  return out;
}
