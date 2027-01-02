#!/usr/bin/env node
// cairnlight_voices_test.cjs <REPO> <module.js> [--quick]
// THE LONG LAND, what one hears and who lives there (package ll-voices): each of the eight lands has its own tune, its own seldom sounds and, where it had none, a small creature. Nothing adds up to something
// loud, whatever meets; the tune of the next land comes in at a bar line with the lanes sunk, and a step over the border and back changes nothing; the night is quiet; the sounds never change what the game
// does; the creatures do what their hints say, hurt nobody and are in no save; the whole of it costs at most 14,000 units in
// the middle tick against the same game without any of it (the game before this package was dearer still, for its loops over the creatures were: plan 5.10). Each with a control: a game that is wrong in one line must fail.
// Sections can be chosen: VOICES_ONLY=limit,lands,border,night,same,creatures,flick,piper,sleek,digger,simmer,gleed,saved,units. ASCII only. Prints "cairnlight_voices_test: PASS".
'use strict';
const fs = require('fs'), path = require('path');
const REPO = path.resolve(process.argv[2] || '.'), MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js')), QUICK = process.argv.includes('--quick');
const V = require(path.join(REPO, 'tools', 'cairnlight_voices.cjs'));
const ONLY = process.env.VOICES_ONLY ? process.env.VOICES_ONLY.split(',') : null;
const CART = require('./cart_text.cjs').readCart('cairnlight', REPO);          // (with the lines as they are written: the controls change whole lines)
const mutate = (from, to, src) => { const s = src || CART; if (s.split(from).length !== 2) throw new Error('the line of a control is not there once: ' + from); return s.replace(from, to); };
let fails = 0, checks = 0; const t0 = Date.now();
const check = (ok, name) => { checks++; if (!ok) { fails++; console.log('FAIL ' + name); } else console.log('ok ' + name); return !!ok; };
const control = (caught, name) => { checks++; if (caught) console.log('ok control ' + name + ': caught'); else { fails++; console.log('FAIL control not caught: ' + name); } };
const SOFT = 256, LAND = ['the Meadows', 'the Emberwood', 'the Low Fens', 'the Teeth', 'the Rime', 'the Pale Sands', 'the Kettles', 'the Cinderlands'];
const OPS = `
    if (op == 720) { for (let mut i: i64 = 0; i < 24; i += 1) { vo_say(i % 2 * 8 + i % 5, load(51), 300, 300, 1500); } }
    if (op == 721) { tracen(vo_rn > 0 ? vo_r / VO_ROW / 3 : 0 - 1); }
    if (op == 722) { tracen(rnd(1000000)); }
    if (op == 723) { creatures_clear(false); g_cr_next2 = 0; }
    if (op == 724) { let mut n: i64 = 0; for (let mut i: i64 = 0; i < NITEM; i += 1) { if (g_it_id[i] == load(51)) { n += g_it_n[i]; } } tracen(n); tracen(inv_count(load(51))); tracen(g_stat_found); }
    if (op == 725) { let c: i64 = load(51); let r: i64 = load(52); let a: i64 = load(53); let x: i64 = c_x(c) + ((isin(a) * r) >> 14); let z: i64 = c_z(c) + ((icos(a) * r) >> 14); g_px = x; g_pz = z; g_py = (top_cell(x >> 8, z >> 8, 61) + 1) * 256; g_vy = 0; player_place(); }
    if (op == 726) { c_add(K_RIMER, g_px + 2000, g_py, g_pz + 2000); }
    if (op == 727) { tracen(g_blows); tracen(g_sp_bad); tracen(c_count(false)); tracen(c_count(true)); }
    if (op == 729) { g_hint_seen = 1 << H_WILD; g_hint_now = 0 - 1; g_hint_q = 0; }
    if (op == 730) { tracen((g_hint_seen >> (H_WILD + 3)) & 1); tracen((g_hint_seen >> H_WILD) & 1); let mut a: i64 = 0; for (let mut i: i64 = 0; i < NC; i += 1) { if (c_k[i] > 9) { a = max(a, c_age[i]); } } tracen(a); }
    if (op == 728) { fi_lc_x = (g_px >> 8) >> 3; fi_lc_z = (g_pz >> 8) >> 3; fi_lc_k = load(51); }
`;
const begin = (src) => V.begin(src || CART, MODULE, 42, OPS);
const state = async (b) => { const e = await b.cmd(703); return { k: e[0], f: e[1], here: e[2], pos: e[3], low: e[4] === 1, under: e[5], deep: e[6], round: e[7] }; };
const wild = async (b) => { const e = await b.cmd(705), o = []; for (let i = 0; i + 6 < e.length; i += 7) o.push({ i: e[i], k: e[i + 1], x: e[i + 2], y: e[i + 3], z: e[i + 4], st: e[i + 5], t: e[i + 6] }); return o; };
// the records of n ticks: cart's and music's, with the tick
async function listen(b, n, each) { const cart = [], music = [], t1 = b.ticks; for (let t = 0; t < n; t++) { if (each) await each(t); else await b.raw(0); const ev = []; V.drain(b.M, t, ev, {}); for (const e of ev) for (let i = 3, k = 0; i < e.length; i += 5, k++) (k < e[2] ? cart : music).push([t].concat(e.slice(i, i + 5))); } void t1; return { cart, music }; }
// how loud together: the volumes of all cart notes that sound at the same time, at its worst
function together(cart) { const ends = []; let worst = 0; for (const r of cart) { for (let i = ends.length - 1; i >= 0; i--) if (ends[i][0] <= r[0]) ends.splice(i, 1); ends.push([r[0] + r[4] * 0.06, r[5]]); worst = Math.max(worst, ends.reduce((s, e) => s + e[1], 0)); } return worst; }
const loud = (music, n) => music.reduce((s, r) => s + r[5] * r[5] * Math.min(r[4], 2000), 0) / n;
const section = async (name, fn) => { if (ONLY && !ONLY.includes(name)) return; console.log('-- ' + name + ' (' + ((Date.now() - t0) / 1000).toFixed(1) + ' s)'); await fn(); };

async function limitSection() {
  const worst = async (src) => { const b = await begin(src); await V.toLand(b, 3); await b.cmd(701, 9000); await b.idle(300); let w = 0; const r = await listen(b, 900, async (t) => { if (t % 7 === 0) await b.cmd(720, 15); else await b.raw(0); }); w = together(r.cart); return { w, n: r.cart.length }; };
  const a = await worst(); check(a.w <= 9 && a.n > 5, 'twenty-four sounds at full volume asked for seven times a second: what sounds together never passes 9 of the 15 a single note may have (' + a.w + ', ' + a.n + ' let through)');
  const c = await worst(mutate('const VO_MAX: i64 = 9;', 'const VO_MAX: i64 = 900;')); control(c.w > 30, 'no limit: ' + c.w);
}

async function landsSection() {
  const heard = []; let errs = 0;
  for (let k = 0; k < 8; k++) {
    const b = await begin(); await V.toLand(b, k); await b.cmd(701, V.HOUR.day); await b.idle(700);
    const s = await state(b), groups = new Map(); let soft = 0; const r = await listen(b, QUICK ? 1500 : 3600, async () => { const e = await b.cmd(721); if (e[0] >= 0) groups.set(e[0], (groups.get(e[0]) || 0) + 1); });
    for (const q of r.cart) if (q[1] & SOFT) soft++;
    await b.cmd(701, V.HOUR.night); await b.idle(400); const n = await listen(b, 600);
    const own = [...groups.keys()].filter((g) => g < 8), lead = [...new Set(r.music.filter((m) => !((m[1] >> 22) & 3) && !(m[1] & 2048)).map((m) => m[2]))];
    heard.push({ k, own, set: new Set(r.music.map((m) => m[2] + ':' + m[4])), n: r.music.length }); errs += b.s.other.filter((l) => /^music:/.test(l)).length;
    check(s.k === k && s.f === 15 && own.length === 1 && own[0] === k, LAND[k] + ': its own tune at full level, and of the lands\' sounds only its own (' + [...groups.keys()] + '; ' + r.cart.length + ' sounds, ' + soft + ' of them soft, together at most ' + together(r.cart) + ')');
    check(r.cart.length / (QUICK ? 25 : 60) < 2.5 && together(r.cart) <= 9, '  seldom and quiet: ' + (r.cart.length / (QUICK ? 25 : 60)).toFixed(2) + ' notes a second');
    check(r.music.length > 100 && n.music.length > 5, '  the music plays by day and by night (' + r.music.length + ', ' + n.music.length + ' notes), ' + lead.length + ' pitches');
  }
  check(errs === 0, 'the console took all eight tunes and their night (' + errs + ' faults told)');
  let least = 1; for (const a of heard) for (const b of heard) if (a.k < b.k) { let same = 0; for (const x of a.set) if (b.set.has(x)) same++; least = Math.min(least, 1 - same / Math.min(a.set.size, b.set.size)); }
  check(least > 0.3, 'no two lands play the same notes: of the pitches and lengths of the nearest pair ' + Math.round(least * 100) + ' % differ');
  const b = await begin(mutate('vo_start(vo_dep ? 8 : k);', 'vo_start(vo_dep ? 8 : (k + 1) % 8);')); await V.toLand(b, 6); await b.cmd(701, V.HOUR.day); await b.idle(300); const g = new Set(); await listen(b, 1500, async () => { const e = await b.cmd(721); if (e[0] >= 0 && e[0] < 8) g.add(e[0]); }); control(!g.has(6) && g.size > 0, 'the sounds of the land next door (' + [...g] + ')');
}

// over a border: the ear is told of another land (the ground stays), and the tune, its lanes and its bar lines are watched
async function crossing(src, ticks, back) {
  const b = await begin(src); await V.toLand(b, 1); await b.cmd(701, V.HOUR.day); await b.idle(900); const log = []; let gap = 0, last = 0, t = 0;
  const r = await listen(b, ticks, async () => { const other = back === undefined || t < back; await b.cmd(728, other ? 7 : 1); t++; const s = await state(b); t++; if (s.f !== undefined) log.push(Object.assign({ t }, s)); });
  for (const m of r.music) { gap = Math.max(gap, m[0] - last); last = m[0]; }
  return { log, gap: gap * 2, r };
}
async function borderSection() {
  const a = await crossing(undefined, 500), f = a.log.map((s) => s.f), low = Math.min(...f), i = a.log.findIndex((s) => s.k === 7), sw = a.log.findIndex((s, j) => j > i && i >= 0 && s.pos < a.log[j - 1].pos);
  check(a.log[0].k === 1 && a.log[a.log.length - 1].k === 7 && f[f.length - 1] === 15, 'the Cinderlands\' tune plays after the border, at its full level (' + (a.log.findIndex((s) => s.k === 7 && s.f === 15) * 2 / 60).toFixed(1) + ' s after it)');
  let jump = 0; for (let j = 1; j < f.length; j++) jump = Math.max(jump, Math.abs(f[j] - f[j - 1])); check(low === 6 && jump <= 1, 'the lanes sink and rise a step at a time (lowest ' + low + ' of 15, largest step ' + jump + ')');
  check(a.gap < 60, 'and the music is never silent: the longest pause between two notes is ' + a.gap + ' ticks');
  const p = a.log[sw - 1]; check(sw > 0 && (p.pos & 15) === 15 && a.log[sw].pos <= 1, 'the next tune begins where a bar of the old one ends (step ' + (p && p.pos) + ')');
  const c = await crossing(undefined, 260, 120); check(c.log.every((s) => s.k === 1 && s.f === 15), 'two seconds over the border and back: nothing changes');
  let m = await crossing(mutate('vo_off > 150 ||', 'vo_off > 0 ||'), 260, 120); control(!m.log.every((s) => s.k === 1 && s.f === 15), 'a tune that follows each step');
  m = await crossing(mutate('if (vo_f > 6) { vo_f -= 1; } else { vo_next(k); }', 'vo_f = 6; vo_next(k);'), 500); let j2 = 0; for (let j = 1; j < m.log.length; j++) j2 = Math.max(j2, Math.abs(m.log[j].f - m.log[j - 1].f)); control(j2 > 1, 'a tune that breaks in (a step of ' + j2 + ')');
  m = await crossing(mutate('music_queue(o[..vo_bn]);', 'music(o[..vo_bn]);'), 500); const q = m.log.findIndex((s) => s.k === 7); control(q > 0 && m.log[q].pos < 2 && (m.log[q - 1].pos & 15) !== 15, 'a tune that starts over in the middle of a bar (step ' + (q > 0 ? m.log[q - 1].pos : '') + ')');
}

async function nightSection() {
  const day = async (src, k) => { const b = await begin(src); await V.toLand(b, k); await b.cmd(701, V.HOUR.day); await b.idle(600); const d = await listen(b, 1800), p0 = (await state(b)).pos; await b.cmd(701, V.HOUR.night); const s1 = await state(b); await b.idle(200); const n = await listen(b, 1800), s2 = await state(b); return { d, n, p0, s1, s2 }; };
  for (const k of QUICK ? [7] : [1, 4, 7]) {
    const a = await day(undefined, k), drums = a.n.music.filter((m) => (m[1] & 7) === 4).length, D = loud(a.d.music, 1800), N = loud(a.n.music, 1800);
    check(a.s2.low && drums === 0 && N < D * 0.5 && a.n.music.length > 10, LAND[k] + ' by night: no drums, and less than half of the sound (' + Math.round(100 * N / D) + ' %)');
  }
  const c = await day(mutate('let n = night_level(); let low = n >= 8 || g_under != 0;', 'let n = 0; let low = false;'), 7); control(c.n.music.filter((m) => (m[1] & 7) === 4).length > 0 || loud(c.n.music, 1800) > loud(c.d.music, 1800) * 0.5, 'a night like a day');
  // under the ground: the night's half, from the same step on; and back
  const b = await begin(); const at = await V.toLand(b, 3); await b.cmd(701, V.HOUR.day); await b.idle(600); const y = at.y - 14; await b.cmd(99, at.x - 2, y, at.z - 2, 5, 0, 3, 5); await b.cmd(120, at.x, y, at.z, 0, 0);
  let before = null, after = null; for (let t = 0; t < 400 && !after; t++) { const s = await state(b); if (s.low) after = s; else before = s; }
  check(after && ((after.pos - before.pos + 128) % 128) <= 1, 'under the ground the tune goes on in its quiet half from the same step (' + (before && before.pos) + ', ' + (after && after.pos) + ')'); await b.idle(100); const s = await state(b); check(s.deep === 1, 'and the game knows it is deep, not only under a roof');
  await b.cmd(120, at.x, at.y, at.z, 0, 0); await b.idle(200); check(!(await state(b)).low, 'and loud again in the open');
}

async function sameSection() {
  { // the pause menu: the game asks for no sound at all, and nothing is made up for afterwards
    const go = async (src) => { const b = await begin(src); await V.toLand(b, 3); await b.cmd(701, V.HOUR.day); await b.idle(900); await b.press(6, 2); const mode = b.st.mode, p = await listen(b, 900); await b.press(6, 1); const q = await listen(b, 60); return { mode, n: p.cart.length + p.music.length, after: together(q.cart) }; };
    const a = await go(); check(a.mode === 3 && a.n === 0 && a.after <= 9, 'in the pause menu the game is silent (' + a.n + ' notes in 15 s, mode ' + a.mode + '), and afterwards no louder than ever (' + a.after + ')');
  }
  // the sounds ask no dice of the game: with them and without them the same run gives the same numbers and the same creatures
  const run = async (src) => { const b = await begin(src); await V.toLand(b, 0); await b.cmd(701, V.HOUR.day); await b.idle(1200); const r = await b.cmd(722); return r.concat((await b.cmd(85)).slice(0, 80)).join(','); };
  const a = await run(), m = await run(mutate(' be_tick(); vo_tick(); }', ' be_tick(); }')); check(a === m, 'the sounds change nothing in the game');
  const c = await run(mutate('fn vo_h(n: i64, m: i64) -> i64 { return hash(vo_t, n) % m; }', 'fn vo_h(n: i64, m: i64) -> i64 { return rnd(m); }')); control(c !== a, 'sounds that throw the game\'s dice');
}

// ---- the creatures ----
const KIND = { 1: [10, 'FLICK', 2], 3: [11, 'PIPER', 3], 4: [12, 'SLEEK', 4], 5: [13, 'DIGGER', 2], 6: [14, 'SIMMER', 3], 7: [15, 'GLEED', 4] };
async function home(src, k, hour) { const b = await begin(src); await V.toLand(b, k); await b.cmd(701, hour || V.HOUR.day); await b.cmd(723); let l = []; for (let t = 0; t < 4000 && !l.length; t += 60) { await b.idle(60); l = await wild(b); } return { b, l }; }
// stands r blocks from creature i on the side a (0 to 4095)
const beside = (b, i, r, a) => b.cmd(725, i, Math.round(r * 256), a || 0);
async function creaturesSection() {
  for (let k = 0; k < 8; k++) {
    const { b, l } = await home(undefined, k), q = KIND[k], kinds = [...new Set(l.map((c) => c.k))];
    if (!q) { check(l.length === 0, LAND[k] + ': none of the new ones (it has its own)'); continue; }
    await b.idle(700); const m = await wild(b), e = await b.cmd(727);
    check(kinds.length === 1 && kinds[0] === q[0] && l.length >= 1 && l.length <= q[2], LAND[k] + ': ' + l.length + ' of ' + q[1]); check(m.length <= q[2] && e[2] <= 8 && e[1] === 0 && e[0] === 0, '  never more than ' + q[2] + ', eight peaceful ones in all, and nobody is hurt (' + e + ')');
  }
}
async function flickSection() {
  // FLICK: up a trunk when one comes, its resin falls once, down again when one has gone
  {
    const at = async (b, i) => (await wild(b)).find((v) => v.i === i);
    const go = async (src) => {
      const b = (await home(src, 1)).b, o = { up: 0, res: 0, down: false };
      for (let n = 0; n < 8 && !o.up; n++) {
        const l = await wild(b); if (!l.length) { await b.idle(300); continue; }
        const c = l[n % l.length]; await beside(b, c.i, 4, n * 900); const y0 = await at(b, c.i); if (!y0) continue;
        for (let t = 0; t < 130; t++) { await b.idle(2); const v = await at(b, c.i); if (!v) break; if (v.st !== 6) continue; o.up = (v.y - y0.y) / 256; await b.idle(3); const e = await b.cmd(724, 129); o.res = e[0] + e[1]; await beside(b, c.i, 14, 1000); for (let u = 0; u < 60 && !o.down; u++) { await b.idle(15); const w = await at(b, c.i); if (!w) break; o.down = w.st === 0 && w.y < v.y - 300; } break; }
      }
      return o;
    };
    const a = await go(); check(a.up > 2.7 && a.res === 1 && a.down, 'a FLICK runs up a trunk (' + a.up.toFixed(1) + ' blocks), lets its resin fall (' + a.res + '), and comes down when one has gone (' + a.down + ')');
    const c = await go(mutate('if (wl_trunk(i)) { wl_st(i, 4); }', 'if (wl_trunk(i) && d < 0) { wl_st(i, 4); }')); control(c.up === 0, 'a FLICK that knows no trees');
  }
}
async function piperSection() {
  // PIPER: they call in turn, in the tune's own notes; something cold near by: three short calls and nobody is to be seen; one comes near: into its hole and out again
  {
    const { b } = await home(undefined, 3); const r = await listen(b, 1800), calls = r.cart.filter((c) => (c[1] & 7) === 2 && c[4] === 260), notes = [1319, 1480, 1568, 1760]; check(calls.length >= 4 && calls.some((c) => notes.includes(c[2])), 'PIPERS call from crag to crag (' + calls.length + ' notes in half a minute)');
    await b.cmd(726); const q = await listen(b, 200), al = q.cart.filter((c) => c[2] === 1760 && c[4] === 60).length, l = await wild(b); check(al >= 2 && l.length > 0 && l.every((c) => c.st === 4), 'a RIMER in the land: ' + al + ' short calls, and all are in their holes');
    await b.cmd(33); await b.cmd(723); await b.idle(600); let m = await wild(b); for (let t = 0; t < 20 && !m.length; t++) { await b.idle(200); m = await wild(b); } await beside(b, m[0].i, 4); await b.idle(40); const near = (await wild(b)).find((c) => c.i === m[0].i); await beside(b, m[0].i, 13); await b.idle(500); const far = (await wild(b)).find((c) => c.i === m[0].i); check(near && near.st === 4 && far && far.st === 0, 'it goes into its hole before whoever comes, and is there again later');
  }
}
async function sleekSection() {
  // SLEEK: the first finds the way down, the others come after it
  {
    const go = async (src) => { const { b } = await home(src, 4); let way = 0, drop = 0, last = 0, n = 0, prev = null; for (let t = 0; t < 60; t++) { await b.idle(30); const l = await wild(b); if (l.length < 2) continue; if (prev) { const p = prev.find((c) => c.i === l[0].i); if (p) { way += Math.hypot(p.x - l[0].x, p.z - l[0].z) / 256; drop += (p.y - l[0].y) / 256; } } last += Math.hypot(l[0].x - l[l.length - 1].x, l[0].z - l[l.length - 1].z) / 256; n++; prev = l; } return { way, drop, last: last / Math.max(1, n), n }; };
    const a = await go(); check(a.way > 20 && a.last < 16 && a.n > 10, 'SLEEKS slide ' + a.way.toFixed(0) + ' blocks in half a minute, the last one ' + a.last.toFixed(1) + ' blocks behind the first');
    const c = await go(mutate('c_hx[i] = c_x(l); c_hz[i] = c_z(l);', 'c_hx[i] = c_x(i); c_hz[i] = c_z(i);')); control(c.last > a.last * 1.3 || c.last > 12, 'SLEEKS that do not follow (' + c.last.toFixed(1) + ')');
  }
}
async function diggerSection() {
  // DIGGER: dives, comes up elsewhere, and now and then there is kindling, never two in half a minute from one
  {
    const go = async (src) => { const { b } = await home(src, 5); let dives = 0, way = 0, prev = new Map(); const was = (await b.cmd(724, 130))[2]; for (let t = 0; t < 240; t++) { await b.idle(30); for (const c of await wild(b)) { const p = prev.get(c.i); if (p && p.st === 0 && c.st === 4) { dives++; p.from = c; } if (p) { way += Math.hypot(p.x - c.x, p.z - c.z) / 256; } prev.set(c.i, c); } } return { dives, way, kind: (await b.cmd(724, 130))[2] - was }; };
    const a = await go(); check(a.dives >= 4 && a.way > 15 && a.kind >= 1 && a.kind <= 8, 'DIGGERS dive ' + a.dives + ' times in two minutes, ' + a.way.toFixed(0) + ' blocks under the sand, and throw up ' + a.kind + ' KINDLING');
    const c = await go(mutate('if (g_time >= c_a[i] && rnd(3) == 0)', 'if (true)')); control(c.kind > 8, 'a DIGGER that always brings something (' + c.kind + ')');
  }
}
async function simmerSection() {
  // SIMMER: up, and down to where it lay, on water
  {
    const go = async (src) => { const { b, l } = await home(src, 6); if (!l.length) return { top: 0, back: 9 }; const c = l[0]; const e = await b.cmd(14, c.x >> 8, (c.y >> 8) - 1, c.z >> 8, 0); let top = 0, back = 99, rose = false; for (let t = 0; t < 1900; t++) { const v = (await wild(b)).find((w) => w.i === c.i); if (!v) break; top = Math.max(top, (v.y - c.y) / 256); if (top > 2) rose = true; if (rose && v.st === 0) { back = Math.abs(v.y - c.y) / 256; break; } } return { top, back, on: e[0] }; };
    const a = await go(); check(a.on === 5 && a.top > 2.5 && a.top < 9 && a.back < 0.5, 'a SIMMER rises ' + a.top.toFixed(1) + ' blocks over its pool and lies on it again');
    const c = await go(mutate('if (c_y(i) <= c_b[i] + 12 || t > 700) { wl_st(i, 0); }', 'if (t > 2) { wl_st(i, 0); }')); control(!(c.back < 0.5), 'a SIMMER that stays up (' + c.back.toFixed(1) + ')');
  }
}
async function gleedSection() {
  // GLEED: stones by day, by night they walk in a file and light the ground; one comes too near: stones
  {
    const go = async (src, hour) => { const { b } = await home(src, 7, hour); let way = 0, prev = null, open = 0, n = 0; for (let t = 0; t < 60; t++) { await b.idle(30); await b.cmd(706); const l = await wild(b); if (prev) for (const c of l) { const p = prev.find((q) => q.i === c.i); if (p) way += Math.hypot(p.x - c.x, p.z - c.z) / 256; n++; if (c.st !== 0) open++; } prev = l; } return { way, open: open / Math.max(1, n) }; };
    const d = await go(undefined, V.HOUR.day), n = await go(undefined, V.HOUR.night); check(d.way < 1 && d.open === 0, 'GLEEDS by day are stones (' + d.way.toFixed(1) + ' blocks in half a minute)'); check(n.way > 8 && n.open > 0.6, 'and walk by night (' + n.way.toFixed(0) + ' blocks, all four)');
    const c = await go(mutate('if (slow && (night_level() < 3 || d < 900))', 'if (slow && d < 900)'), V.HOUR.day); control(c.way > 1, 'GLEEDS that never sleep');
  }
}
async function savedSection() {
  // none of them is in a save; what was said of them once is not said again
  {
    const { Bot } = require(path.join(__dirname, 'cairnlight_bot.cjs'));
    const go = async (src) => { const b = (await home(src, 5)).b; await b.cmd(729, 0); await b.idle(5); let told = 0; for (let t = 0; t < 40 && !told; t++) { const l = await wild(b); if (l.length) await beside(b, l[0].i, 8, t * 700); await b.idle(20); told = (await b.cmd(730))[0]; } await b.cmd(17); await b.idle(60); await b.flush(); const n = new Bot(b.M, b.host, { LL_BOWL: 12 }); await n.boot(src || CART, { seed: 42, ops: V.OPS + OPS }); await n.toTitle(); await n.press(4, 8); const e = await n.cmd(730); return { told, mode: n.st.mode, again: e[1], age: e[2] }; };
    const a = await go(); check(a.mode === 2 && a.age < 20, 'a saved world that is opened again holds none of them: whoever is there has just come (' + a.age + ' ticks)'); check(a.told === 1 && a.again === 1, 'one is told about a DIGGER when one sees it, and the world remembers what it has told (here: about the FLICK)');
    const c = await go(mutate('((ld[EXT0 + 16] & 0x3FFFFFFF) << 32)', '((ld[EXT0 + 16] & 0xFFFFFF) << 32)')); control(c.mode === 2 && c.again === 0, 'a save read with too few bits for the hints');
  }
}

async function unitsSection() {
  const bare = (() => { let s = mutate(' be_tick(); vo_tick(); }', ' be_tick(); }'); s = mutate('if (g_world == 3 && g_mode != M_TITLE) { vo_music(); return; }', '', s); return mutate('if (g_world == 3) { wl_spawn(); return; }', 'if (g_world == 3) { return; }', s); })();
  const mid = async (src, k, h) => { const b = await begin(src); await V.toLand(b, k); await b.cmd(701, h); await b.idle(900); const u = []; for (let t = 0; t < 1800; t++) { await b.raw(0); u.push(b.s.units); } u.sort((p, q) => p - q); return { mid: u[900], p99: u[1782], max: u[1799] }; };
  const lands = QUICK ? [3, 6] : [0, 1, 2, 3, 4, 5, 6, 7]; let worst = -1e9, top = 0;
  for (const k of lands) for (const h of QUICK ? [V.HOUR.day] : [V.HOUR.day, V.HOUR.night]) { const a = await mid(undefined, k, h), z = await mid(bare, k, h); worst = Math.max(worst, a.mid - z.mid); top = Math.max(top, a.max); console.log('  ' + LAND[k] + (h > 20000 ? ' by night' : ' by day') + ': ' + (a.mid - z.mid) + ' units more in the middle, ' + (a.p99 - z.p99) + ' in one tick of a hundred; the dearest tick ' + a.max); }
  check(worst <= 14000, 'sounds, tune and up to four creatures: at most 14,000 units in the middle tick (' + worst + ')'); check(top < 2000000, 'no tick over 2,000,000 (' + top + ')');
  const c = await mid(mutate('fn vo_tick() {\n', 'fn vo_tick() {\n let mut x9 = 0; for (let mut i9 = 0; i9 < 3000; i9 += 1) { x9 += vox_get(i9, 3, 3); }\n'), 3, V.HOUR.day), z = await mid(bare, 3, V.HOUR.day); control(c.mid - z.mid > 14000, 'sounds that search the land each tick (' + (c.mid - z.mid) + ')');
}

async function main() {
  await section('limit', limitSection); await section('lands', landsSection); await section('border', borderSection); await section('night', nightSection); await section('same', sameSection); await section('creatures', creaturesSection); await section('flick', flickSection); await section('piper', piperSection); await section('sleek', sleekSection); await section('digger', diggerSection);
  await section('simmer', simmerSection); await section('gleed', gleedSection); await section('saved', savedSection); await section('units', unitsSection);
  console.log(checks + ' checks, ' + fails + ' failed, ' + ((Date.now() - t0) / 1000).toFixed(0) + ' s (time is information only)'); console.log('cairnlight_voices_test: ' + (fails ? 'FAIL' : 'PASS')); process.exit(fails ? 1 : 0);
}
main().catch((e) => { console.log(e && e.stack || e); console.log('cairnlight_voices_test: FAIL (exception)'); process.exit(1); });
